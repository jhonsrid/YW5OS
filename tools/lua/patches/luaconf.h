/*
 * luaconf.h for yw5os (i486DX or above, freestanding, x87 FPU).
 *
 * Differences from stock:
 *   - 32-bit int Lua integers, IEEE-754 double Lua numbers (native FPU).
 *   - LUA_USE_C89: still on -- avoids %a/%A and strtold variants the
 *     freestanding ulib snprintf doesn't implement. (l_sprintf is
 *     redirected to our own formatter that does handle %g/%f/%e.)
 *   - l_sprintf -> yw5os_lua_sprintf (knows how to format doubles).
 *   - lua_str2number -> yw5os_lua_strtod (real double parser).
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
#define LUA_FLOAT_TYPE      LUA_FLOAT_DOUBLE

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

/* --- numbers: IEEE-754 double, native x87 (486DX+ assumed) --- */
#define LUA_NUMBER         double
#define l_floatatt(n)      (DBL_##n)
#define LUAI_UACNUMBER     double
#define LUA_NUMBER_FRMLEN  ""
#define LUA_NUMBER_FMT     "%.14g"
#define LUA_NUMBER_FMT_N   "%.17g"
#define l_mathop(op)       op
/* ulib.c's strtod is a stub (libc.so, fixed address, returns 0.0).
 * lua_syshims.c provides a real double parser under a unique name. */
extern double yw5os_lua_strtod(const char *s, char **endp);
#define lua_str2number(s,p) yw5os_lua_strtod((s), (p))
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
/* l_sprintf goes through our wrapper -- it understands %g/%f/%e and
 * delegates everything else to ulib's snprintf. ulib's snprintf alone
 * has no float support, which is why this redirection exists. */
extern int yw5os_lua_sprintf(char *s, int sz, const char *fmt, ...);
#define l_sprintf(s,sz,f,...)    yw5os_lua_sprintf((s), (sz), (f), __VA_ARGS__)

/* lua_strx2number is used by the lexer for `0x...` numeric literals.
 * Our strtod handles hex. */
#define lua_strx2number(s,p)     lua_str2number(s,p)

/* REPL line input. ulib's fgets has no echo or line editing, which is
 * fine over the local console (kernel TTY does its own line discipline)
 * but unusable over telnet -- telnetd negotiates char-at-a-time with
 * server-side echo, so the server has to echo and handle backspace
 * itself (compare bin/sh.c). yw5os_lua_readline is socket-aware. */
struct lua_State;
extern char *yw5os_lua_readline(char *buf, const char *prompt);
#define lua_initreadline(L)              ((void)L)
#define lua_readline(buff, prompt)       yw5os_lua_readline((buff), (prompt))
#define lua_saveline(line)               ((void)line)
#define lua_freeline(line)               ((void)line)

/* %a (hex float) printing -- ulib's snprintf can't do %a, so we route
 * through the same yw5os_lua_sprintf wrapper which implements it. */
#define lua_number2strx(L,b,sz,f,n)  \
    ((void)L, yw5os_lua_sprintf(b, sz, f, (LUAI_UACNUMBER)(n)))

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
