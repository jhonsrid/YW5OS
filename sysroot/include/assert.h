#ifndef _ASSERT_H
#define _ASSERT_H

#ifdef NDEBUG
#define assert(expr) ((void)0)
#else
#define assert(expr) \
    ((expr) ? (void)0 : \
     (printf("assert failed: %s at %s:%d\n", #expr, __FILE__, __LINE__), abort()))
#endif

#endif
