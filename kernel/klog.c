/*
 * klog.c - Kernel ring buffer log
 *
 * Subsystems call klog("tcp", "fmt", ...) instead of printf so the
 * messages don't paint over user output. Each entry carries a wall
 * clock timestamp (gettime() = Unix epoch, populated to ~25/1/1
 * before DHCP sets the clock), a sequence number, and the subsystem
 * tag. Userland reads the buffer via SYS_klog_dump.
 *
 * Userland processes can also push entries via SYS_rlog so daemons
 * (telnetd, etc.) can keep their progress reports out of the
 * console.
 */

#include "types.h"
#include "string.h"
#include "spinlock.h"
#include "printf.h"
#include "timer.h"
#include "klog.h"

typedef __builtin_va_list va_list;
#define va_start(ap, last) __builtin_va_start(ap, last)
#define va_end(ap)         __builtin_va_end(ap)

static struct klog_entry klog_buf[KLOG_NENTRIES];
static int    klog_head;     /* next slot to write into */
static int    klog_count;    /* live entries, capped at KLOG_NENTRIES */
static uint32 klog_seq;
static struct spinlock klog_lock;

void klog_init(void)
{
    spinlock_init(&klog_lock, "klog");
}

static void copy_field(char *dst, int dstmax, const char *src)
{
    int i = 0;
    if (src) {
        while (src[i] && i < dstmax - 1) {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = 0;
}

void klog(const char *tag, const char *fmt, ...)
{
    char tmp[KLOG_MSG_MAX];

    va_list ap;
    va_start(ap, fmt);
    vsnprintf_k(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);

    acquire(&klog_lock);
    struct klog_entry *e = &klog_buf[klog_head];
    e->epoch = gettime();
    e->seq   = ++klog_seq;
    copy_field(e->tag, KLOG_TAG_MAX, tag);
    copy_field(e->msg, KLOG_MSG_MAX, tmp);
    klog_head = (klog_head + 1) % KLOG_NENTRIES;
    if (klog_count < KLOG_NENTRIES)
        klog_count++;
    release(&klog_lock);
}

/* Copy up to `max` of the most recent entries (oldest first) into
 * `out`. Returns the number actually written. */
int klog_dump(struct klog_entry *out, int max)
{
    if (max <= 0)
        return 0;

    acquire(&klog_lock);
    int n = (klog_count < max) ? klog_count : max;
    /* The ring holds klog_count entries ending just before klog_head.
       Caller asked for the newest n; their start index in the ring
       is therefore (head - n) mod NENTRIES. */
    int start = (klog_head - n + KLOG_NENTRIES) % KLOG_NENTRIES;
    for (int i = 0; i < n; i++) {
        int idx = (start + i) % KLOG_NENTRIES;
        out[i] = klog_buf[idx];
    }
    release(&klog_lock);
    return n;
}
