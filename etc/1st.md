Welcome to yw5os/i486

Commands: beep, bench, bounce, cat, cd, charset, chmod, clear, cp,
          date, df, dmesg, du, echo, edit, gfxtest, lua, ls, mem, 
          mkdir, more, mv, ping, play, ps, pwd, rm, runtests, shutdown,
          sleep, stress, tcpc, tcptest, telnetd, time, top, vgmplay,
          wc, yget

Shell:    Builtins: cd, exit, export, env, jobs, fg, bg, kill, sh
          Pipes: cmd | cmd   Redirect: > >> <   Background: cmd &
          Wildcards: * ?   History: Up/Down   Tab completion

Install:  setup                (install yw5os to IDE hard disk from floppy)
          reclaim              (free kernel image copy for live floppy use)

Telnet:   telnet <host> <port> (telnet INTO machine, qemu: 2323, 86box: 2023)
Web get:  yget <page>          (Supports http and https)
HostFS:   cd /host             (if hostfs.py is running)
Lua:      lua <script>         (scripts/bounce.lua, scripts/gorillas.bas)
Help:     more /docs/<...>.md  (see /docs for documentation)
