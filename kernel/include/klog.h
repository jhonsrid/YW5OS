#pragma once

#include "types.h"

#define KLOG_NENTRIES 128
#define KLOG_TAG_MAX  16
#define KLOG_MSG_MAX  112

/* On-disk-stable layout: user space reads these via SYS_klog_dump,
 * so the kernel and user/ulib.h definitions must match exactly. */
struct klog_entry {
    uint32 epoch;                 /* gettime() at the moment of logging */
    uint32 seq;                   /* monotonically increasing            */
    char   tag[KLOG_TAG_MAX];     /* subsystem name, NUL-terminated      */
    char   msg[KLOG_MSG_MAX];     /* message body, NUL-terminated        */
};

void klog_init(void);
void klog(const char *tag, const char *fmt, ...);
int  klog_dump(struct klog_entry *out, int max);
