# Shell

Programs live in `/bin/`. The shell automatically searches `/bin/` when a bare command name is used.

## Built-in Commands

| Command | Description |
|---------|-------------|
| `cd dir` | Change directory |
| `export NAME=VALUE` | Set environment variable |
| `env` | Print all environment variables |
| `jobs` | List background jobs |
| `fg [%N]` | Bring job to foreground |
| `bg [%N]` | Resume stopped job in background |
| `kill [-SIG] PID\|%JOB` | Send signal to process or job |
| `sh script.sh` | Run a shell script |
| `exit [N]` / `logout [N]` | Exit the shell with optional status |

## Syntax Features

| Feature | Example |
|---------|---------|
| Pipes | `ls \| more` |
| Output redirect | `echo hello > file` |
| Append redirect | `echo more >> file` |
| Input redirect | `cat < file` |
| Background | `sleep 10 &` |
| Glob `*` | `ls *.md` (match zero or more chars) |
| Glob `?` | `ls /dev/???` (match exactly one char) |
| `$?` | Exit status of last command |

Globs expand against the filesystem before the command runs. If no files match, the pattern is passed through as-is. Hidden files (starting with `.`) are skipped unless the pattern starts with `.`.

Filenames or arguments containing spaces or other shell metacharacters can be passed using POSIX-style quoting:

```sh
$ cat '/host/My Documents/notes.txt'           # single quotes -- fully literal
$ cat "/host/some path/file with spaces.txt"   # double quotes -- \<char> escapes work inside
$ cat /host/some\ path/file\ with\ spaces.txt  # backslash escapes one char at a time
$ rm 'foo & bar.txt'                            # & inside quotes is not background
$ echo data > 'output with spaces.txt'          # works for redirection targets too
```

Quoting protects spaces, tabs, `&`, `|`, `>`, and `<` from the tokeniser. Single quotes have no escapes inside; double quotes accept `\<char>` to embed a literal quote or backslash.

## Line Editing

| Key | Action |
|-----|--------|
| Left/Right arrows | Move cursor within the line |
| Up/Down arrows | Browse command history |
| Backspace | Delete character before cursor |
| Delete | Delete character at cursor |
| Tab | Filename completion |
| Ctrl-U | Kill entire line |
| Ctrl-D | EOF (exit on empty line) |
| Ctrl-C | Send SIGINT to foreground process |

Line editing works on both the local console and over telnet.

## Filename Completion

Hit TAB on the trailing word and the shell looks at the directory the prefix names (or the cwd if there's no `/`):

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
