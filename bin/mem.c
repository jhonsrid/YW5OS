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

    /* Usable = everything except the reserved hole (page 0 + VGA/ROM).
       The equation is: usable = kernel + free + allocated + ramdisk. */
    uint32 usable = mi.total - mi.kern_reserved;

    /* Kernel image = code + named pools + other statics. */
    uint32 kern_pools = mi.kern_bufcache + mi.kern_tcp + mi.kern_hostfs;

    /* Dynamic pages consumed from the free pool since boot. */
    uint32 dyn_total = mi.user_total + mi.kstacks + mi.pipes
                     + mi.alloc_other;

    /* Kernel static = usable - free - dynamic - ramdisk - imgcopy. */
    uint32 kern_total = usable - mi.free - dyn_total
                      - mi.ramdisk - mi.kern_imgcopy;
    uint32 kern_other = kern_total > (mi.kern_code + kern_pools)
                          ? kern_total - mi.kern_code - kern_pools : 0;

    printf("Memory:\n");
    printf("  Total           %6u KiB (reserved %u KiB for VGA ROM etc not shown)\n",
        usable / 1024, mi.kern_reserved / 1024);
    printf("  Kernel          %6u KiB\n", kern_total / 1024);
    printf("    Code + data   %6u KiB\n", mi.kern_code / 1024);
    printf("    Disk cache    %6u KiB  (%u bufs)\n",
        mi.kern_bufcache / 1024, mi.kern_bufcache / 4096);
    printf("    TCP pools     %6u KiB\n", mi.kern_tcp / 1024);
    printf("    HostFS pool   %6u KiB\n", mi.kern_hostfs / 1024);
    printf("    Other statics %6u KiB\n", kern_other / 1024);
    printf("  Allocated       %6u KiB\n", dyn_total / 1024);
    printf("    User procs    %6u KiB\n", mi.user_total / 1024);
    printf("    Kernel stacks %6u KiB\n", mi.kstacks / 1024);
    printf("    Pipes         %6u KiB\n", mi.pipes / 1024);
    printf("    Page tables   %6u KiB\n", mi.alloc_other / 1024);
    if (mi.ramdisk)
        printf("  RAM disk        %6u KiB\n", mi.ramdisk / 1024);
    if (mi.kern_imgcopy)
        printf("  Kernel image    %6u KiB  run 'reclaim' to free, (can't run 'setup' after!)\n",
            mi.kern_imgcopy / 1024);
    printf("  Free            %6u KiB\n", mi.free / 1024);
    return 0;
}
