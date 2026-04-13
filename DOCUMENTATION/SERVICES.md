# Boot Services

## /etc/autoexec.txt

At boot, `init` (PID 1) reads `/etc/autoexec.txt` and launches each listed program as a background service. One program path per line. Lines starting with `#` are comments. Empty lines are ignored.

Default contents:

```
# Services to launch at boot (one per line)
/bin/telnetd
```

Services are fire-and-forget -- init forks and execs each one but does not restart them if they exit. Init's main `wait()` loop reaps their zombies.

## Adding a service

1. Add the program's full path to `/etc/autoexec.txt` (one per line)
2. Rebuild the filesystem with `make`

Example:

```
# Services to launch at boot (one per line)
/bin/telnetd
/bin/myservice
```

The service inherits init's console file descriptors (fd 0/1/2 = `/dev/console`). Services that don't need the console (like telnetd) should close them early to avoid interfering with the interactive shell.

## Built-in services

| Service | Port | Description |
|---|---|---|
| telnetd | 23 | Remote shell over TCP with telnet negotiation. Forks a child per connection, wires the socket to fd 0/1/2, and execs `/bin/sh`. Supports character-at-a-time mode, server-side echo, command history (up/down arrows), and Ctrl-C via the kernel's `tty_pid` mechanism. |
