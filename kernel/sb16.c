/*
 * sb16.c - Sound Blaster 16 driver (ISA, port 0x220, IRQ5, DMA channel 5)
 *
 * Output path:
 *   user write -> appends to a kernel ring buffer (sleeps if full)
 *   IRQ5       -> copies the next DMA_HALF bytes from the ring into the
 *                 just-played half of the DMA double-buffer, padding with
 *                 silence on underrun
 *
 * Configuration: 44.1 kHz, 16-bit signed, stereo. Matches what the existing
 * /dev/audio user programs (beep, play) write.
 *
 * The DMA buffer lives in kernel .bss; V2P() of a kernel symbol is well
 * below 16 MiB on our layout, satisfying the ISA-DMA 24-bit constraint.
 * Aligning the 16 KiB buffer to 32 KiB ensures it never crosses a 64 KiB
 * boundary (the other ISA-DMA constraint).
 */

#include "types.h"
#include "x86.h"
#include "vm.h"
#include "string.h"
#include "printf.h"
#include "pic.h"
#include "trap.h"
#include "proc.h"
#include "fs.h"
#include "file.h"
#include "sb16.h"

/* ---- Sound Blaster 16 register layout (base + offset) ---- */
#define SB_BASE         0x220
#define SB_MIXER_ADDR   (SB_BASE + 0x4)
#define SB_MIXER_DATA   (SB_BASE + 0x5)
#define SB_RESET        (SB_BASE + 0x6)
#define SB_READ_DATA    (SB_BASE + 0xA)
#define SB_WRITE        (SB_BASE + 0xC)
#define SB_READ_STATUS  (SB_BASE + 0xE)
#define SB_INT_ACK_8    (SB_BASE + 0xE)
#define SB_INT_ACK_16   (SB_BASE + 0xF)

#define SB_IRQ          5

/* ---- DMA buffer (double-buffered) ---- */
#define DMA_HALF        8192
#define DMA_SIZE        (2 * DMA_HALF)
static char dma_buf[DMA_SIZE] __attribute__((aligned(32768)));

/* ---- Ring buffer between user writes and the IRQ refill path ---- */
#define RING_SIZE       65536
static char    ring[RING_SIZE];
static volatile uint32 ring_head;   /* writer index */
static volatile uint32 ring_tail;   /* reader (IRQ) index */

static int      sb_present;
static volatile int playing_half;   /* 0 or 1, currently playing half */

static void io_wait(void)
{
    for (volatile int i = 0; i < 100; i++)
        (void)inb(0x80);
}

/* ---- DSP ---- */

static int dsp_reset(void)
{
    outb(SB_RESET, 1);
    io_wait();
    outb(SB_RESET, 0);

    for (int i = 0; i < 200; i++) {
        if (inb(SB_READ_STATUS) & 0x80) {
            uint8 r = inb(SB_READ_DATA);
            if (r == 0xAA)
                return 0;
        }
        io_wait();
    }
    return -1;
}

static void dsp_write(uint8 v)
{
    while (inb(SB_WRITE) & 0x80)
        ;
    outb(SB_WRITE, v);
}

static uint8 dsp_read(void)
{
    while (!(inb(SB_READ_STATUS) & 0x80))
        ;
    return inb(SB_READ_DATA);
}

static void mixer_write(uint8 reg, uint8 val)
{
    outb(SB_MIXER_ADDR, reg);
    outb(SB_MIXER_DATA, val);
}

/* ---- 8237 secondary controller, channel 5 (16-bit DMA) ---- */

static void dma16_program(uint32 pa, uint32 nbytes)
{
    /* Channel 5 = ch1 of secondary controller (channels 4..7).
       Address/count for 16-bit channels are in WORDS not bytes. */
    uint32 word_addr = (pa >> 1) & 0xFFFF;
    uint32 page      = (pa >> 16) & 0xFF;
    uint32 nwords    = nbytes / 2;

    outb(0xD4, 0x05);                 /* mask channel 5 (4 | 1) */

    outb(0xD8, 0xFF);                 /* clear flip-flop */

    /* Mode: single (01) | inc (0) | auto-init (1) | read mem (10) | ch 1 */
    outb(0xD6, 0x59);

    /* Address (word offset within the 128 KiB page region) */
    outb(0xC4,  word_addr        & 0xFF);
    outb(0xC4, (word_addr >> 8)  & 0xFF);
    outb(0x8B, page);                 /* page register for ch5 */

    /* Count */
    outb(0xD8, 0xFF);
    outb(0xC6,  (nwords - 1)        & 0xFF);
    outb(0xC6, ((nwords - 1) >> 8)  & 0xFF);

    outb(0xD4, 0x01);                 /* unmask channel 5 */
}

/* ---- Driver init ---- */

void sb16_init(void)
{
    if (dsp_reset() < 0) {
        printf("sb16: not detected at 0x%x\n", SB_BASE);
        sb_present = 0;
        return;
    }

    dsp_write(0xE1);                  /* DSP version */
    uint8 maj = dsp_read();
    uint8 min = dsp_read();
    printf("sb16: DSP version %d.%d\n", maj, min);
    if (maj < 4) {
        printf("sb16: need DSP 4.x, got %d.%d\n", maj, min);
        sb_present = 0;
        return;
    }

    /* Mixer: IRQ5 (bit 1), DMA1 (bit 1) for 8-bit, DMA5 (bit 5) for 16-bit */
    mixer_write(0x80, 0x02);          /* IRQ select: IRQ5 */
    mixer_write(0x81, 0x22);          /* DMA select: ch1 (8-bit) | ch5 (16-bit) */

    /* All output channels at maximum (0xFF). The SB16 mixer uses
     * the high 5 bits of these registers (0xF8 = max), so 0xFF and
     * 0xF8 are equivalent — we write 0xFF for clarity. We program
     * both the SB16-native registers (0x30/0x31 etc.) and the
     * SB Pro compat register (0x22) so both code paths see full
     * volume. The MIDI/FM pair (0x34/0x35) carries the OPL3 output. */
    mixer_write(0x22, 0xFF);          /* SB Pro compat master L/R */
    mixer_write(0x30, 0xFF);          /* master L                 */
    mixer_write(0x31, 0xFF);          /* master R                 */
    mixer_write(0x32, 0xFF);          /* PCM (voice) L            */
    mixer_write(0x33, 0xFF);          /* PCM (voice) R            */
    mixer_write(0x34, 0xFF);          /* MIDI/FM L (OPL3)         */
    mixer_write(0x35, 0xFF);          /* MIDI/FM R (OPL3)         */

    /* 44.1 kHz output sample rate (CD quality, native SB16 rate). */
    dsp_write(0x41);
    dsp_write((44100 >> 8) & 0xFF);
    dsp_write( 44100       & 0xFF);

    /* Pre-fill the buffer with silence so the first wrap doesn't pop. */
    memset(dma_buf, 0, DMA_SIZE);

    /* Program ISA DMA over the entire double buffer (auto-init wraps it). */
    dma16_program(V2P(dma_buf), DMA_SIZE);

    /*
     * Start playback. The DSP block length is HALF the DMA buffer so the
     * SB16 raises an IRQ at the midpoint and at the end (we get an IRQ
     * once per played half).
     *
     * 0xB6: 16-bit, output, auto-init, FIFO on
     * mode: 0x10 (signed) | 0x20 (stereo) = 0x30
     * length passed in 16-bit words minus 1
     */
    dsp_write(0xB6);
    dsp_write(0x30);
    uint32 block_words = DMA_HALF / 2;
    dsp_write( (block_words - 1)        & 0xFF);
    dsp_write(((block_words - 1) >> 8)  & 0xFF);

    playing_half = 0;
    ring_head = ring_tail = 0;

    pic_unmask(SB_IRQ);
    sb_present = 1;

    printf("sb16: 44100 Hz 16-bit stereo, dma=%u B @ pa=0x%x\n",
           DMA_SIZE, V2P(dma_buf));
}

/* ---- IRQ handler ---- */

static void refill_half(int half)
{
    char *dst = dma_buf + half * DMA_HALF;
    uint32 want = DMA_HALF;
    uint32 fill = 0;

    /* Pull as much as available from the ring */
    uint32 avail = ring_head - ring_tail;
    if (avail > want)
        avail = want;
    while (fill < avail) {
        uint32 chunk = avail - fill;
        uint32 ring_off = ring_tail % RING_SIZE;
        uint32 contig = RING_SIZE - ring_off;
        if (chunk > contig)
            chunk = contig;
        memmove(dst + fill, ring + ring_off, chunk);
        ring_tail += chunk;
        fill      += chunk;
    }

    /* Pad with silence on underrun */
    if (fill < want)
        memset(dst + fill, 0, want - fill);
}

void sb16_intr(void)
{
    if (!sb_present)
        return;

    /* Read mixer reg 0x82 (interrupt status) to find out which IRQ
       source actually fired. Bit 0 = 8-bit DMA, bit 1 = 16-bit DMA,
       bit 2 = MPU-401. We MUST ack via the matching port (0x22E for
       8-bit, 0x22F for 16-bit) or the SB16 keeps the IRQ line
       asserted and we storm. QEMU is permissive and would clear
       either way; 86Box is strict. */
    outb(SB_MIXER_ADDR, 0x82);
    uint8 status = inb(SB_MIXER_DATA);

    if (status & 0x01)
        (void)inb(SB_INT_ACK_8);

    if (status & 0x02) {
        (void)inb(SB_INT_ACK_16);

        /* The half that just finished is `playing_half`. The SB16 has
           wrapped to the other half. Refill the just-finished half. */
        int just_finished = playing_half;
        playing_half ^= 1;

        refill_half(just_finished);

        /* Wake any writer waiting for ring space. */
        wakeup((void *)&ring_head);
    }
}

/* ---- /dev/audio device hooks ---- */

int audiowrite(int user, char *src, int n)
{
    (void)user;
    if (!sb_present)
        return -1;

    int written = 0;
    while (written < n) {
        cli();
        while ((ring_head - ring_tail) >= RING_SIZE) {
            if (curproc && curproc->killed) {
                return -1;
            }
            sleep((void *)&ring_head);
        }
        uint32 free_bytes = RING_SIZE - (ring_head - ring_tail);
        uint32 chunk = (uint32)(n - written);
        if (chunk > free_bytes)
            chunk = free_bytes;

        /* Copy in (handles wrap-around). */
        uint32 ring_off = ring_head % RING_SIZE;
        uint32 contig = RING_SIZE - ring_off;
        if (chunk <= contig) {
            memmove(ring + ring_off, src + written, chunk);
        } else {
            memmove(ring + ring_off, src + written, contig);
            memmove(ring,            src + written + contig, chunk - contig);
        }
        ring_head += chunk;
        written   += chunk;
        sti();
    }
    return written;
}

int audioread(int user, char *dst, int n)
{
    (void)user; (void)dst; (void)n;
    return 0;
}

void audioinit(void)
{
    devsw[DEV_AUDIO].read  = audioread;
    devsw[DEV_AUDIO].write = audiowrite;
}
