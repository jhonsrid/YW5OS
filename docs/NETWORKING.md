# Networking

The kernel includes a small TCP/IP stack driving an ISA NE2000-compatible NIC (`ne2k_isa` in QEMU, real cards in 86Box). Layered as:

| Layer | Notes |
|---|---|
| Driver | NE2000 at I/O 0x300, IRQ 9 -- `ne2000_init` reads the MAC out of the PROM |
| Ethernet | Frame TX/RX, type-based demultiplex |
| ARP | Resolves next-hop MACs, broadcast on cold cache, special-cases 0xFFFFFFFF |
| IPv4 | Single-address host, no fragmentation |
| ICMP | Echo reply (ping responder); `kping` syscall for outgoing pings with single in-flight slot |
| UDP | Minimal, used by DHCP |
| DHCP | Synchronous client at boot, 3-second timeout, falls back to static `10.0.2.15/24` if no lease |
| TCP | Multi-TCB pool, BSD-style `accept` returns a new fd, single retransmit slot per TCB driven by the timer IRQ, RFC 6298 RTO defaults |

The address obtained at boot (along with mask, gateway, DNS, and lease) is logged via `klog` under the `net` tag -- see `dmesg net`. Use `ping`, `echod`, `tcpc`, and `telnetd` from the shell.

```bash
$ ping 10.0.2.2
PING 10.0.2.2  32 bytes payload
seq=1  time=0.412 ms
seq=2  time=0.298 ms
...
```

# Remote Shell over Telnet

`init` runs a hardcoded list of system services after kernel init has completed but before launching the interactive shell. The default list is just `/bin/telnetd`, which opens a TCP listener on port 23 and forks a shell session per connection (`socket → bind → listen → accept → fork → dup2(c, 0/1/2) → exec /bin/sh`). With the QEMU `hostfwd` from the Makefile:

```bash
$ nc localhost 2323
$ ps
  PID  PPID STATE   SIZE  CMD
    1     0 sleep   8192  init
    2     1 sleep   12288 sh
    3     1 sleep   8192  telnetd
    4     3 run     12288 sh
$ exit
```

Exit a session via the `exit`/`logout` builtin, Ctrl-D on an empty line, or by closing the client. The shell auto-detects whether stdin is a terminal (`fstat → T_DEVICE`) or a socket and switches between raw-keystroke + history input and a plain line-buffered read loop accordingly. `more` does the same and reads `$LINES`/`$COLUMNS` from the environment for screen sizing over telnet.

Console-only syscalls (`fbmap`, `readraw`, `readraw_nb`, `setfgpid`) are gated on the calling process owning at least one fd to the local console -- telnet sessions can't grab the framebuffer or steal keystrokes from whoever is at the keyboard. `bounce` and `gfxtest` therefore exit cleanly with `fbmap failed` over telnet, while `play`/`vgmplay`/`more`/`ps`/etc. work normally.
