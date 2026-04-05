/*
 * memtest.c - Test sbrk, malloc, and free
 */

#include "ulib.h"

int main(int argc, char **argv)
{
    (void)argc; (void)argv;

    printf("memtest: testing sbrk and malloc\n");

    /* Test 1: raw sbrk */
    char *p = sbrk(4096);
    if (p == (char *)-1) {
        printf("FAIL: sbrk failed\n");
        exit(1);
    }
    printf("  sbrk(4096) = %x\n", (unsigned int)p);
    p[0] = 'A';
    p[4095] = 'Z';
    printf("  wrote to sbrk'd memory OK\n");

    /* Test 2: malloc */
    char *a = malloc(100);
    char *b = malloc(200);
    char *c = malloc(100);
    if (!a || !b || !c) {
        printf("FAIL: malloc returned null\n");
        exit(1);
    }
    printf("  malloc(100)=%x malloc(200)=%x malloc(100)=%x\n",
           (unsigned int)a, (unsigned int)b, (unsigned int)c);

    /* Write to each allocation */
    for (int i = 0; i < 100; i++) a[i] = 'A';
    for (int i = 0; i < 200; i++) b[i] = 'B';
    for (int i = 0; i < 100; i++) c[i] = 'C';

    /* Verify */
    int ok = 1;
    for (int i = 0; i < 100; i++) if (a[i] != 'A') ok = 0;
    for (int i = 0; i < 200; i++) if (b[i] != 'B') ok = 0;
    for (int i = 0; i < 100; i++) if (c[i] != 'C') ok = 0;

    if (!ok) {
        printf("FAIL: memory corruption\n");
        exit(1);
    }
    printf("  read/write verified OK\n");

    /* Test 3: free and re-allocate */
    free(b);
    char *d = malloc(150);
    if (!d) {
        printf("FAIL: malloc after free failed\n");
        exit(1);
    }
    printf("  free(b), malloc(150)=%x\n", (unsigned int)d);
    for (int i = 0; i < 150; i++) d[i] = 'D';

    free(a);
    free(c);
    free(d);

    printf("memtest: all tests passed\n");
    return 0;
}
