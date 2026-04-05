#include "types.h"
#include "string.h"

void *memset(void *dst, int c, size_t n)
{
    uint8 *d = (uint8 *)dst;
    while (n--)
        *d++ = (uint8)c;
    return dst;
}

void *memcpy(void *dst, const void *src, size_t n)
{
    uint8 *d = (uint8 *)dst;
    const uint8 *s = (const uint8 *)src;
    while (n--)
        *d++ = *s++;
    return dst;
}

void *memmove(void *dst, const void *src, size_t n)
{
    if (dst < src)
        return memcpy(dst, src, n);

    uint8 *d = (uint8 *)dst + n;
    const uint8 *s = (const uint8 *)src + n;
    while (n--)
        *--d = *--s;
    return dst;
}

int strlen(const char *s)
{
    int n = 0;
    while (*s++)
        n++;
    return n;
}
