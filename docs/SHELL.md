# Shell Built-ins

Programs live in `/bin/`. The shell automatically searches `/bin/` when a bare command name is used.

Shell built-ins are:

| Command | Description |
|---------|-------------|
| `cd dir` | Change directory (shell builtin) |
| `export NAME=VALUE` | Set environment variable (shell builtin) |
| `env` | Print all environment variables (shell builtin) |
| `jobs` / `fg [%N]` / `bg` | Background-job control (shell builtins) |
| `kill [-SIG] PID|%JOB` | Send a signal (shell builtin) |
| `exit [N]` / `logout [N]` | Exit the shell (shell builtin) |

# Shell features
Pipes (`echo hello | cat`), output redirection (`echo test > file`), append (`echo more >> file`), and input redirection (`cat < file`) are supported.

Filenames or arguments containing spaces or other shell metacharacters can be passed using POSIX-style quoting:

```sh
$ cat '/host/My Documents/notes.txt'           # single quotes -- fully literal
$ cat "/host/some path/file with spaces.txt"   # double quotes -- \<char> escapes work inside
$ cat /host/some\ path/file\ with\ spaces.txt  # backslash escapes one char at a time
$ rm 'foo & bar.txt'                            # & inside quotes is not background
$ echo data > 'output with spaces.txt'          # works for redirection targets too
```

Quoting protects spaces, tabs, `&`, `|`, `>`, and `<` from the tokeniser. Single quotes have no escapes inside; double quotes accept `\<char>` to embed a literal quote or backslash.

# Filename completion
**Tab completion** of filenames is wired into the interactive `readline` (local console; not over telnet, where the line discipline lives in the remote terminal). Hit TAB on the trailing word and the shell looks at the directory the prefix names (or the cwd if there's no `/`):

```sh
$ cat /etc/ep<TAB>
$ cat /etc/epoch                     # unique → tail filled in, file gets a trailing space
$ cd /b<TAB>
beep   bin   bounce                  # multiple → list and redraw, longest common prefix added
$ cd /b
```

Directories complete with a trailing `/` (no closing-quote / no trailing space) so you can keep tabbing deeper. Files complete with a trailing space (and the closing quote, if you opened one).

The completion logic understands all three quoting styles for both reading the typed prefix AND writing the inserted suffix:

```sh
$ cat my\ doc<TAB>                   # decodes to "my doc", inserts ument.txt with spaces backslash-escaped
$ cat 'My Doc<TAB>                   # single-quoted, inserts uments' (closes the quote on file, leaves it open on dir)
$ cat "My Doc<TAB>                   # double-quoted, escapes any new " or \ or $ in the inserted suffix
```

Tab completion goes through the same `opendir`/`readdir` syscalls as everything else, so it works transparently inside `/host` as well.

Shell scripts (`.sh` files) are supported: `sh script.sh` or just `script.sh` if the file has a `.sh` extension or `#!/bin/sh` shebang. `$?` expands to the exit status of the last command.
