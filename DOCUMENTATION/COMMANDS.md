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
| `cc src.c -o out` | Convenience wrapper for `tcc` with the on-disk sysroot flags pre-applied |
| `wc [files...]` | Count lines, words, bytes |
| `more [file]` | Page through file (Space=next page, Enter=next line, q=quit) |
| `date` | Show current date and time |
| `date -s EPOCH` | Set clock from Unix timestamp |
| `pwd` | Print working directory |
| `sleep N` | Sleep for N seconds |
| `beep [freq] [ms]` | Play a tone through SB16 (default: 440 Hz, 1000 ms) |
| `play file.wav` | Play a 16-bit stereo WAV file (any rate, resampled to 44.1 kHz) |
| `memtest` | Test sbrk/malloc/free |
| `gfxtest` | Draw graphics to framebuffer |
| `chmod MODE file` | Change file permissions (octal, e.g. 755, 644) |
| `clear` | Clear the screen |
| `ps` | List processes (pid, ppid, state, size, name) |
| `dmesg [tag]` | Print the kernel ring-buffer log; filter by subsystem tag |
| `ping HOST [count]` | ICMP echo request, prints round-trip times |
| `echod [port]` | Tiny TCP echo server (default port 23) |
| `tcpc HOST PORT` | Connect to a TCP service and shovel bytes |
| `telnetd` | Inetd-style remote shell over TCP (port 23) -- auto-started by init |
| `shutdown` | ACPI S5 power-off |
| `runtests` | Run automated test suite |
