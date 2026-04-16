# User commands

Programs live in `/bin/`. The shell automatically searches `/bin/` when a bare command name is used.

| Command | Description |
|---------|-------------|
| `echo [args...]` | Print arguments |
| `cat [files...]` | Concatenate and print files (stdin if none) |
| `ls [-l] [dir]` | List directory contents (`-l` for type and size) |
| `mkdir dir` | Create a directory |
| `rm file` | Remove a file |
| `cp src dst` | Copy file (`cp f1 f2 ... dir` for many) |
| `mv src dst` | Move/rename file (link+unlink within one fs) |
| `wc [files...]` | Count lines, words, bytes |
| `more [file]` | Page through file (Space=next page, Enter=next line, q=quit) |
| `edit [files...]` | Full-screen text editor (MS-DOS EDIT style). Alt+key for menus, Ctrl-B mark, Ctrl-X/C/V cut/copy/paste, multi-file windows |
| `date` | Show current date and time |
| `date -s EPOCH` | Set clock from Unix timestamp |
| `pwd` | Print working directory |
| `sleep N` | Sleep for N seconds |
| `chmod MODE file` | Change file permissions (octal, e.g. 755, 644) |
| `clear` | Clear the screen |
| `df` | Show filesystem disk space usage |
| `du [dir]` | Show disk usage of files/directories |
| `mem` | Show memory usage breakdown (kernel, user, free) |
| `ps` | List processes (pid, ppid, state, size, name) |
| `top` | Live CPU usage per process, refreshes every second. Ctrl-C to exit |
| `time cmd [args]` | Run a command and print elapsed wall-clock time |
| `dmesg [tag]` | Print kernel ring-buffer log; filter by subsystem tag |
| `charset` | Display the CP437 character set (console only) |
| `bench` | CPU benchmark -- integer, memory, branch, and syscall tests. Reports ops/sec for comparing emulator performance |
| `stress` | Kernel stress test -- hammers syscalls, fork/wait, pipes, malloc/free. Includes memory leak detection. Ctrl-C for report |
| `ping HOST [count]` | ICMP echo request, prints round-trip times. Supports hostnames via DNS |
| `yget URL [file]` | Download a file via HTTP. Follows redirects. Supports DNS hostnames. Output to stdout or file |
| `tcpc HOST PORT` | Connect to a TCP service and shovel bytes |
| `tcptest [host]` | TCP/IP test suite -- tests ping, DNS, TCP echo, HTTP. Requires tools/tcptest.py on host |
| `telnetd` | Remote shell over TCP (port 23) -- auto-started via /etc/autoexec.txt |
| `beep [freq] [ms]` | Play a tone through SB16 (default: 440 Hz, 1000 ms) |
| `play file.wav` | Play a 16-bit stereo WAV file (any rate, resampled to 44.1 kHz) |
| `vgmplay file.vgm` | Play VGM music files through the OPL3 FM synth. Pass a directory to shuffle-play all .vgm files (n/p=next/prev, q=quit) |
| `gfxtest` | VGA Mode 13h graphics test pattern |
| `bounce` | Spinning checkerboard ball demo (Mode 13h, 60 fps) |
| `cc src.c -o out` | Convenience wrapper for `tcc` with sysroot flags pre-applied |
| `tcc` | TCC 0.9.27 C compiler (cross-compiled to i386, self-hosting) |
| `shutdown` | ACPI S5 power-off |
| `memtest` | Test sbrk/malloc/free |
| `runtests` | Run automated test suite (126 tests) |
