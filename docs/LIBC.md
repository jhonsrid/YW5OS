# User-Space C Library

Basic (very incomplete) libc for writing user programs:

| Category | Functions |
|----------|-----------|
| **I/O** | `printf`, `sprintf`, `snprintf`, `sscanf`, `puts`, `gets` |
| **FILE\* stdio** | `fopen`, `fclose`, `fread`, `fwrite`, `fgets`, `fputs`, `fprintf`, `fseek`, `ftell`, `feof`, `fgetc`, `fputc`, `fdopen`, `fflush` |
| **Memory** | `malloc`, `calloc`, `realloc`, `free`, `sbrk` |
| **String** | `strcpy`, `strncpy`, `strcat`, `strcmp`, `strncmp`, `strlen`, `strchr`, `strrchr`, `strstr`, `strdup`, `strtok`, `memcpy`, `memmove`, `memset`, `memcmp` |
| **ctype** | `isdigit`, `isalpha`, `isalnum`, `isspace`, `isupper`, `islower`, `isprint`, `ispunct`, `isxdigit`, `iscntrl`, `isgraph`, `toupper`, `tolower` |
| **Conversion** | `atoi`, `strtol`, `strtoul`, `abs` |
| **Sort/Search** | `qsort` |
| **Nonlocal jump** | `setjmp`, `longjmp` |
| **Signals** | `signal`, `kill`, `sigreturn` |
| **Environment** | `getenv`, `setenv`, `unsetenv` |
| **Directories** | `opendir`, `readdir`, `closedir`, `mkdir`, `chdir`, `getcwd` |
| **Files** | `open`, `close`, `read`, `write`, `lseek`, `stat`, `fstat`, `access`, `unlink`, `link`, `rename`, `remove`, `dup`, `pipe` |
| **Process** | `fork`, `exec`, `execv`, `wait`, `wait2`, `waitpid`, `waitnh`, `exit`, `_exit`, `getpid`, `sleep`, `usleep`, `setfgpid`, `ps` |
| **Time** | `time`, `clock`, `uptime`, `uptime_us`, `gettime`, `setclock` |
| **Networking** | `socket`, `bind`, `listen`, `accept`, `connect`, `ping` |
| **Logging** | `rlog`, `klog_dump` |
| **Audio/Video** | `fbmap`, `fbinfo`, `fbflip`, `fbvsync`, `fbpresent`, `opl3`, `audioflush` |
| **Other** | `abort`, `errno`, `shutdown` |
