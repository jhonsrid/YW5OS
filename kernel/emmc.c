/*
 * emmc.c - BCM2835 EMMC (SD card) driver
 *
 * Provides sector-level read/write for the filesystem.
 * Uses polling (no DMA) for simplicity.
 *
 * The EMMC controller is at 0x20300000.
 * QEMU emulates this when launched with -sd <image>.
 *
 * References:
 *   - BCM2835 ARM Peripherals, section 5 (EMMC)
 *   - SD Host Controller Simplified Specification
 */

#include "types.h"
#include "buf.h"
#include "printf.h"
#include "string.h"

#define EMMC_BASE       0x20300000

/* EMMC registers (offsets from base) */
#define EMMC_ARG2       (*(volatile uint32 *)(EMMC_BASE + 0x00))
#define EMMC_BLKSIZECNT (*(volatile uint32 *)(EMMC_BASE + 0x04))
#define EMMC_ARG1       (*(volatile uint32 *)(EMMC_BASE + 0x08))
#define EMMC_CMDTM      (*(volatile uint32 *)(EMMC_BASE + 0x0C))
#define EMMC_RESP0      (*(volatile uint32 *)(EMMC_BASE + 0x10))
#define EMMC_RESP1      (*(volatile uint32 *)(EMMC_BASE + 0x14))
#define EMMC_RESP2      (*(volatile uint32 *)(EMMC_BASE + 0x18))
#define EMMC_RESP3      (*(volatile uint32 *)(EMMC_BASE + 0x1C))
#define EMMC_DATA       (*(volatile uint32 *)(EMMC_BASE + 0x20))
#define EMMC_STATUS     (*(volatile uint32 *)(EMMC_BASE + 0x24))
#define EMMC_CONTROL0   (*(volatile uint32 *)(EMMC_BASE + 0x28))
#define EMMC_CONTROL1   (*(volatile uint32 *)(EMMC_BASE + 0x2C))
#define EMMC_INTERRUPT  (*(volatile uint32 *)(EMMC_BASE + 0x30))
#define EMMC_IRPT_MASK  (*(volatile uint32 *)(EMMC_BASE + 0x34))
#define EMMC_IRPT_EN    (*(volatile uint32 *)(EMMC_BASE + 0x38))
#define EMMC_CONTROL2   (*(volatile uint32 *)(EMMC_BASE + 0x3C))

/* Status register bits */
#define SR_READ_AVAILABLE  0x00000800
#define SR_WRITE_AVAILABLE 0x00000400
#define SR_DAT_INHIBIT     0x00000002
#define SR_CMD_INHIBIT     0x00000001

/* Interrupt register bits */
#define INT_CMD_DONE    0x00000001
#define INT_DATA_DONE   0x00000002
#define INT_WRITE_RDY   0x00000010
#define INT_READ_RDY    0x00000020
#define INT_ERROR       0x00008000
#define INT_ERR_MASK    0xFFFF0000

/* Command flags */
#define CMD_NEED_APP    0x80000000
#define CMD_RSPNS_48    0x00020000
#define CMD_RSPNS_136   0x00010000
#define CMD_RSPNS_48B   0x00030000
#define CMD_ISDATA      0x00200000
#define CMD_DAT_RD      0x00000010
#define CMD_DAT_WR      0x00000000

/* SD commands */
#define CMD_GO_IDLE     0x00000000
#define CMD_ALL_SEND_CID  0x02000000
#define CMD_SEND_REL_ADDR 0x03000000
#define CMD_SELECT_CARD   0x07000000
#define CMD_SEND_IF_COND  0x08000000
#define CMD_STOP_TRANS    0x0C000000
#define CMD_READ_SINGLE   0x11000000
#define CMD_READ_MULTI    0x12000000
#define CMD_WRITE_SINGLE  0x18000000
#define CMD_WRITE_MULTI   0x19000000
#define CMD_APP_CMD       0x37000000
#define CMD_SET_BUS_WIDTH 0x06000000  /* ACMD6 */
#define CMD_SEND_OP_COND  0x29000000  /* ACMD41 */

static uint32 sd_rca;      /* Relative Card Address */
static int sd_ok;           /* Card initialized successfully */

static void delay(int n)
{
    volatile int i;
    for (i = 0; i < n; i++)
        ;
}

static int emmc_send_cmd(uint32 cmd, uint32 arg)
{
    /* Wait for command line to be free */
    int timeout = 100000;
    while ((EMMC_STATUS & SR_CMD_INHIBIT) && timeout--)
        ;
    if (timeout <= 0) return -1;

    /* Clear interrupt flags */
    EMMC_INTERRUPT = EMMC_INTERRUPT;

    /* Set argument and send command */
    EMMC_ARG1 = arg;
    EMMC_CMDTM = cmd;

    /* Wait for command complete */
    timeout = 100000;
    while (!(EMMC_INTERRUPT & (INT_CMD_DONE | INT_ERROR)) && timeout--)
        ;
    if (timeout <= 0) return -1;

    uint32 intr = EMMC_INTERRUPT;
    EMMC_INTERRUPT = INT_CMD_DONE;  /* Acknowledge */

    if (intr & INT_ERROR) {
        EMMC_INTERRUPT = intr;  /* Clear errors */
        return -1;
    }

    return 0;
}

static int emmc_send_app_cmd(uint32 cmd, uint32 arg)
{
    /* Send CMD55 (APP_CMD) first */
    if (emmc_send_cmd(CMD_APP_CMD | CMD_RSPNS_48, sd_rca) < 0)
        return -1;
    return emmc_send_cmd(cmd, arg);
}

void emmc_init(void)
{
    sd_ok = 0;

    /* SDHCI reset sequence */
    /* Reset the complete host controller */
    EMMC_CONTROL1 = 0;
    EMMC_CONTROL1 |= (1 << 24);  /* SRST_HC — reset host circuit */
    delay(10000);

    /* Wait for reset complete */
    int timeout = 10000;
    while ((EMMC_CONTROL1 & (1 << 24)) && timeout--)
        delay(100);
    if (timeout <= 0) {
        printf("emmc: reset timeout\n");
        return;
    }

    /* Set clock:
     * Internal clock enable (bit 0)
     * Clock divider: 0x68 = 104 → base_clock / (2 * 104) ≈ 400kHz for init
     * Data timeout: max (0xE << 16)
     */
    EMMC_CONTROL1 = (0xE << 16) | (0x68 << 8) | 1;
    delay(10000);

    /* Wait for internal clock stable (bit 1) */
    timeout = 10000;
    while (!(EMMC_CONTROL1 & 0x2) && timeout--)
        delay(100);
    if (timeout <= 0) {
        printf("emmc: clock not stable\n");
        return;
    }

    /* Enable SD clock (bit 2) */
    EMMC_CONTROL1 |= 0x4;
    delay(10000);

    /* Enable all interrupt status bits, but don't generate IRQs */
    EMMC_IRPT_MASK = 0xFFFFFFFF;
    EMMC_IRPT_EN = 0;
    EMMC_INTERRUPT = 0xFFFFFFFF;

    /* CMD0: GO_IDLE_STATE */
    if (emmc_send_cmd(CMD_GO_IDLE, 0) < 0) {
        printf("emmc: CMD0 failed\n");
        return;
    }

    /* CMD8: SEND_IF_COND (voltage check) */
    if (emmc_send_cmd(CMD_SEND_IF_COND | CMD_RSPNS_48, 0x1AA) < 0) {
        printf("emmc: CMD8 failed\n");
        return;
    }

    /* ACMD41: SEND_OP_COND — wait for card ready */
    timeout = 100;
    while (timeout--) {
        if (emmc_send_app_cmd(CMD_SEND_OP_COND | CMD_RSPNS_48,
                              0x50FF8000) < 0)  /* HCS + voltage */
            continue;
        if (EMMC_RESP0 & 0x80000000)  /* Card ready bit */
            break;
        delay(100000);
    }
    if (timeout <= 0) {
        printf("emmc: ACMD41 timeout\n");
        return;
    }

    /* CMD2: ALL_SEND_CID */
    if (emmc_send_cmd(CMD_ALL_SEND_CID | CMD_RSPNS_136, 0) < 0) {
        printf("emmc: CMD2 failed\n");
        return;
    }

    /* CMD3: SEND_RELATIVE_ADDR */
    if (emmc_send_cmd(CMD_SEND_REL_ADDR | CMD_RSPNS_48, 0) < 0) {
        printf("emmc: CMD3 failed\n");
        return;
    }
    sd_rca = EMMC_RESP0 & 0xFFFF0000;

    /* CMD7: SELECT_CARD */
    if (emmc_send_cmd(CMD_SELECT_CARD | CMD_RSPNS_48B, sd_rca) < 0) {
        printf("emmc: CMD7 failed\n");
        return;
    }

    /* Set 4-bit bus width: ACMD6 */
    emmc_send_app_cmd(CMD_SET_BUS_WIDTH | CMD_RSPNS_48, 2);
    EMMC_CONTROL0 |= 0x2;  /* 4-bit mode in host controller */

    sd_ok = 1;
    printf("emmc: SD card initialized (rca=%x)\n", sd_rca >> 16);
}

/*
 * emmc_read_block - Read one 512-byte block from the SD card.
 */
static int emmc_read_block(uint32 sector, void *buf)
{
    if (!sd_ok) return -1;

    /* Wait for data line free */
    int timeout = 100000;
    while ((EMMC_STATUS & SR_DAT_INHIBIT) && timeout--)
        ;
    if (timeout <= 0) return -1;

    /* Set block size and count */
    EMMC_BLKSIZECNT = (1 << 16) | 512;

    /* CMD17: READ_SINGLE_BLOCK
     * For SDSC cards, address is in bytes; for SDHC, in blocks.
     * QEMU's 64MB card is SDSC, so multiply by 512. */
    if (emmc_send_cmd(CMD_READ_SINGLE | CMD_RSPNS_48 | CMD_ISDATA | CMD_DAT_RD,
                      sector * 512) < 0)
        return -1;

    /* Wait for read ready */
    timeout = 100000;
    while (!(EMMC_INTERRUPT & INT_READ_RDY) && timeout--)
        ;
    if (timeout <= 0) return -1;
    EMMC_INTERRUPT = INT_READ_RDY;

    /* Read 512 bytes (128 x 32-bit words) */
    uint32 *dst = (uint32 *)buf;
    for (int i = 0; i < 128; i++)
        dst[i] = EMMC_DATA;

    /* Wait for transfer complete */
    timeout = 100000;
    while (!(EMMC_INTERRUPT & INT_DATA_DONE) && timeout--)
        ;
    EMMC_INTERRUPT = INT_DATA_DONE;

    return 0;
}

/*
 * emmc_write_block - Write one 512-byte block to the SD card.
 */
static int emmc_write_block(uint32 sector, const void *buf)
{
    if (!sd_ok) return -1;

    int timeout = 100000;
    while ((EMMC_STATUS & SR_DAT_INHIBIT) && timeout--)
        ;
    if (timeout <= 0) return -1;

    EMMC_BLKSIZECNT = (1 << 16) | 512;

    /* CMD24: WRITE_SINGLE_BLOCK (byte address for SDSC) */
    if (emmc_send_cmd(CMD_WRITE_SINGLE | CMD_RSPNS_48 | CMD_ISDATA,
                      sector * 512) < 0)
        return -1;

    /* Wait for write ready */
    timeout = 100000;
    while (!(EMMC_INTERRUPT & INT_WRITE_RDY) && timeout--)
        ;
    if (timeout <= 0) return -1;
    EMMC_INTERRUPT = INT_WRITE_RDY;

    /* Write 512 bytes */
    const uint32 *src = (const uint32 *)buf;
    for (int i = 0; i < 128; i++)
        EMMC_DATA = src[i];

    /* Wait for transfer complete */
    timeout = 100000;
    while (!(EMMC_INTERRUPT & INT_DATA_DONE) && timeout--)
        ;
    EMMC_INTERRUPT = INT_DATA_DONE;

    return 0;
}

/*
 * emmc_rw - Read or write a buffer cache block.
 *           Called from bio.c (bread/bwrite).
 *
 * Each filesystem block is BSIZE bytes.  The SD card uses 512-byte
 * sectors, so one block requires BSIZE/512 consecutive sector I/Os.
 */
#define SECTORS_PER_BLOCK (BSIZE / 512)

void emmc_rw(struct buf *b, int write)
{
    if (!sd_ok)
        panic("emmc: no SD card (use -sd fs.img)");

    uint32 base_sector = b->blockno * SECTORS_PER_BLOCK;

    for (int i = 0; i < SECTORS_PER_BLOCK; i++) {
        uint8 *p = b->data + i * 512;
        if (write) {
            if (emmc_write_block(base_sector + i, p) < 0)
                panic("emmc: write failed block %u sector %u",
                      b->blockno, base_sector + i);
        } else {
            if (emmc_read_block(base_sector + i, p) < 0)
                panic("emmc: read failed block %u sector %u",
                      b->blockno, base_sector + i);
        }
    }
}
