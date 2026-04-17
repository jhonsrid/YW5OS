/*
 * shutdown - Power off via ACPI S5
 *
 * The kernel does the actual port write (user mode can't issue out
 * instructions). On QEMU this triggers a clean machine shutdown; on
 * real hardware it would require a real ACPI implementation, which
 * yw5os does not have.
 */

#include "ulib.h"

int main(int argc, char **argv)
{
    (void)argc; (void)argv;
    printf("shutting down...\n");
    sleep(1);                /* let the message hit the wire */
    shutdown();              /* never returns on success */
    /* If we got here, the kernel printed an error and halted. */
    return 1;
}
