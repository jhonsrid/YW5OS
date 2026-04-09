/*
 * cc - Convenience wrapper around tcc.
 *
 * Just execs /bin/tcc with the on-target sysroot flags
 *   -B/lib -I/include -lc -static
 * prepended, so users can write
 *
 *     cc charset.c -o charset
 *
 * instead of having to remember the full incantation. Bare tcc
 * still works for callers that need different flags.
 */

#include "ulib.h"

#define MAXARGS 32

int main(int argc, char **argv)
{
    char *new_argv[MAXARGS];
    int n = 0;

    new_argv[n++] = "tcc";
    new_argv[n++] = "-B/lib";
    new_argv[n++] = "-I/include";
    new_argv[n++] = "-static";

    for (int i = 1; i < argc && n < MAXARGS - 2; i++)
        new_argv[n++] = argv[i];

    /* -lc must come after the input source so the linker resolves
       the references. */
    new_argv[n++] = "-lc";
    new_argv[n]   = 0;

    exec("/bin/tcc", new_argv);
    printf("cc: cannot exec /bin/tcc\n");
    return 1;
}
