/*
 * luaconf.h for yw5os (i486, no FPU, freestanding).
 *
 * Differences from stock:
 *   - LUA_32BITS: 32-bit int + float (less soft-float surface).
 *   - LUA_USE_C89: avoids snprintf-return-value assumptions, %a/%A,
 *     strtof/strtold variants.
 *   - lua_getlocaledecpoint hard-wired to '.'.
 *   - LUA_PATH_DEFAULT / LUA_CPATH_DEFAULT point at yw5os paths.
 *   - luai_likely/luai_unlikely stripped of __builtin_expect (still works).
 *   - LUAI_MAXSTACK shrunk to keep the binary small.
 */

#ifndef luaconf_h
#define luaconf_h

#include <limits.h>
#include <stddef.h>

#define LUAI_IS32INT    ((UINT_MAX >> 30) >= 3)

/* --- integer & float types (LUA_32BITS: int + float) --- */
#define LUA_INT_INT         1
#define LUA_INT_LONG        2
#define LUA_INT_LONGLONG    3
#define LUA_FLOAT_FLOAT     1
#define LUA_FLOAT_DOUBLE    2
#define LUA_FLOAT_LONGDOUBLE 3

#define LUA_INT_TYPE        LUA_INT_INT
#define LUA_FLOAT_TYPE      LUA_FLOAT_FLOAT

#define LUA_C89_NUMBERS     0

/* --- paths --- */
#define LUA_PATH_SEP   ";"
#define LUA_PATH_MARK  "?"
#define LUA_EXEC_DIR   "!"
#define LUA_VDIR       LUA_VERSION_MAJOR "." LUA_VERSION_MINOR
#define LUA_LDIR       "/lib/lua/" LUA_VDIR "/"
#define LUA_CDIR       "/lib/lua/" LUA_VDIR "/"
#define LUA_PATH_DEFAULT  \
    LUA_LDIR "?.lua;" LUA_LDIR "?/init.lua;" \
    "/scripts/?.lua;/scripts/?/init.lua;" \
    "./?.lua;./?/init.lua"
#define LUA_CPATH_DEFAULT "./?.so"
#define LUA_DIRSEP        "/"
#define LUA_IGMARK        "-"

/* --- API marks --- */
#define LUA_API     extern
#define LUALIB_API  LUA_API
#define LUAMOD_API  LUA_API

/* --- compat knobs (off) --- */
#define LUA_COMPAT_GLOBAL
#define lua_strlen(L,i)              lua_rawlen(L, (i))
#define lua_objlen(L,i)              lua_rawlen(L, (i))
#define lua_equal(L,a,b)             lua_compare(L,(a),(b),LUA_OPEQ)
#define lua_lessthan(L,a,b)          lua_compare(L,(a),(b),LUA_OPLT)

/* --- numbers: single precision float --- */
#define LUA_NUMBER         float
#define l_floatatt(n)      (FLT_##n)
#define LUAI_UACNUMBER     double    /* vararg promotion type */
#define LUA_NUMBER_FRMLEN  ""
#define LUA_NUMBER_FMT     "%.7g"
#define LUA_NUMBER_FMT_N   "%.9g"
#define l_mathop(op)       op##f
/* Bypass ulib.c's stub strtof (fixed address in libc.so returns 0.0)
 * — lua_syshims.c provides a real parser under a unique name. */
extern float yw5os_lua_strtof(const char *s, char **endp);
#define lua_str2number(s,p) yw5os_lua_strtof((s), (p))
#define l_floor(x)         (l_mathop(floor)(x))

/* --- integers: int --- */
#define LUA_INTEGER         int
#define LUA_INTEGER_FRMLEN  ""
#define LUA_MAXINTEGER      INT_MAX
#define LUA_MININTEGER      INT_MIN
#define LUA_MAXUNSIGNED     UINT_MAX
#define LUA_INTEGER_FMT     "%" LUA_INTEGER_FRMLEN "d"
#define LUAI_UACINT         LUA_INTEGER
#define lua_integer2str(s,sz,n)  l_sprintf((s), sz, LUA_INTEGER_FMT, (LUAI_UACINT)(n))
#define LUA_UNSIGNED        unsigned LUAI_UACINT

/* --- C89-ish shims --- */
#define l_sprintf(s,sz,f,i)      snprintf(s,sz,f,i)

/* lua_strx2number is used by the lexer when the source says 0x... so
 * it must actually convert. Our libm-alike provides strtof which tries
 * hex. Alias to the normal strtof-based path. */
#define lua_strx2number(s,p)     lua_str2number(s,p)

/* lua_number2strx emits hex (%a). Our snprintf doesn't do %a — but we
 * also have no soft-float double path. Provide a readable-ish textual
 * fallback so the library doesn't fail to link. */
#define lua_number2strx(L,b,sz,f,n)  \
    ((void)L, l_sprintf(b, sz, "%.7g", (LUA_NUMBER)(n)))

#define lua_pointer2str(b,sz,p)  l_sprintf(b,sz,"%p",p)

#define LUA_KCONTEXT    ptrdiff_t  /* no intptr_t dance needed */

/* No locale: decimal point is always '.'. */
#define lua_getlocaledecpoint()    '.'

/* __builtin_expect exists in clang — keep the hints. */
#if !defined(luai_likely)
#define luai_likely(x)      (__builtin_expect(((x) != 0), 1))
#define luai_unlikely(x)    (__builtin_expect(((x) != 0), 0))
#endif

/* --- tunables (shrunk a bit for a 486) --- */
#define LUA_EXTRASPACE   (sizeof(void *))
#define LUA_IDSIZE       60
#define LUAL_BUFFERSIZE  ((int)(16 * sizeof(void*) * sizeof(lua_Number)))
#define LUAI_MAXALIGN    lua_Number n; double u; void *s; lua_Integer i; long l

/* yw5os: swap Lua's stock luaL_openselectedlibs() with a wrapper that
 * also registers `yw5os` (and its .vga / .opl3 / .audio submodules) as
 * a global. Implementation lives in tools/lua/hw/yw5os_hw.c. */
struct lua_State;
extern void luai_openlibs_yw5os(struct lua_State *L);
#define luai_openlibs(L)  luai_openlibs_yw5os(L)

#endif
