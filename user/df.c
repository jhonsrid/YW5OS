/*
 * df - Report disk free space on the local filesystem.
 *
 * Single root fs, single line of output. Sizes shown in 1 KiB
 * units. The kernel reads the bitmap and inode table directly via
 * the SYS_statfs syscall.
 */

#include "ulib.h"

int main(int argc, char **argv)
{
    (void)argc; (void)argv;

    struct statfs st;
    if (statfs(&st) < 0) {
        printf("df: statfs failed\n");
        return 1;
    }

    /* Convert blocks to 1 KiB units. BSIZE is 4096, so each block
       is 4 KiB. Use a uint32 multiply that can't overflow for our
       128 MiB image. */
    unsigned int kb_total = (st.blocks * (st.bsize / 1024));
    unsigned int kb_free  = (st.bfree  * (st.bsize / 1024));
    unsigned int kb_used  = kb_total - kb_free;
    unsigned int pct_used = kb_total ? (kb_used * 100 + kb_total / 2) / kb_total : 0;

    printf("Filesystem    1K-blocks      Used  Available  Use%%  IFree/ITotal\n");
    printf("/                 %6u    %6u     %6u   %3u%%   %u/%u\n",
           kb_total, kb_used, kb_free, pct_used, st.ifree, st.inodes);

    return 0;
}
