/*
 * mem - Display memory usage summary.
 */

#include "ulib.h"

int main(int argc, char **argv)
{
    (void)argc; (void)argv;

    struct meminfo mi;
    if (meminfo(&mi) < 0) {
        printf("mem: meminfo failed\n");
        return 1;
    }

    /* Kernel image = code + named pools + other statics. */
    uint32 kern_pools = mi.kern_bufcache + mi.kern_tcp + mi.kern_hostfs;
    uint32 kern_other = mi.kern_code > 0 ? 0 : 0;  /* residual below */
    uint32 kern_image = mi.kern_code + kern_pools;

    /* Compute kern_other as any part of the kernel image not
       accounted for by code+data and the named pools. We derive
       it from the total: total = reserved + kern_image + free + dyn.
       So kern_image_actual = total - reserved - free - dyn_total. */
    uint32 dyn_total = mi.user_total + mi.kstacks + mi.pipes
                     + mi.alloc_other;
    uint32 kern_actual = mi.total - mi.kern_reserved - mi.free - dyn_total;
    kern_other = kern_actual > kern_image ? kern_actual - kern_image : 0;

    printf("Memory:\n");
    printf("  Total              %6u KiB\n", mi.total / 1024);
    printf("  Free               %6u KiB\n", mi.free / 1024);
    printf("  Reserved           %6u KiB  (null guard + VGA/ROM hole)\n",
           mi.kern_reserved / 1024);
    printf("  Kernel             %6u KiB\n", (kern_image + kern_other) / 1024);
    printf("    Code + data      %6u KiB\n", mi.kern_code / 1024);
    printf("    Disk cache       %6u KiB  (%u bufs)\n",
           mi.kern_bufcache / 1024, mi.kern_bufcache / 4096);
    printf("    TCP pools        %6u KiB\n", mi.kern_tcp / 1024);
    printf("    HostFS pool      %6u KiB\n", mi.kern_hostfs / 1024);
    printf("    Other statics    %6u KiB  (proc, inodes, files, klog...)\n",
           kern_other / 1024);
    printf("  Allocated          %6u KiB\n", dyn_total / 1024);
    printf("    User procs       %6u KiB\n", mi.user_total / 1024);
    printf("    Kernel stacks    %6u KiB\n", mi.kstacks / 1024);
    printf("    Pipes            %6u KiB\n", mi.pipes / 1024);
    printf("    Page tables etc  %6u KiB\n", mi.alloc_other / 1024);

    return 0;
}
