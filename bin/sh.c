/*
 * sh.c - Simple shell
 *
 * Supports:
 *   - Command execution: cmd arg1 arg2 ...
 *   - Pipes: cmd1 | cmd2
 *   - Output redirect: cmd > file, cmd >> file
 *   - Input redirect: cmd < file
 *   - Background jobs: cmd &
 *   - Shell scripts: sh script.sh or ./script.sh (reads lines and executes)
 *   - Builtins: cd, export, env, jobs, fg, bg
 */

#include "ulib.h"

#define MAXARGS 64
#define MAXLINE 256
#define HISTSIZE 32
#define MAXJOBS  8

static int last_status;  /* Exit status of last command ($?) */

/* ---- Background-job table ---- *
 *
 * Each entry tracks one shell-launched background pipeline. We don't
 * have process groups, so a "job" here is a single pid (the head of
 * the pipeline) -- pipelines run in background as a unit because the
 * shell forks one helper that internally waits on both halves before
 * returning, but in practice the shell itself only knows about the
 * top-level pid. Good enough for the bg/fg/jobs UX.
 *
 * job_id is what the user sees as `[N]` and is independent of pid;
 * it gets reused as slots free up. 0 means "free slot".
 */
typedef struct {
    int  job_id;
    int  pid;
    char cmd[MAXLINE];
} job_t;

static job_t jobs_tbl[MAXJOBS];
static int   next_job_id = 1;
static int   interactive;   /* 1 = VGA console, 0 = socket/pipe */

static int jobs_add(int pid, const char *cmd)
{
    for (int i = 0; i < MAXJOBS; i++) {
        if (jobs_tbl[i].job_id == 0) {
            jobs_tbl[i].job_id = next_job_id++;
            jobs_tbl[i].pid    = pid;
            strncpy(jobs_tbl[i].cmd, cmd, MAXLINE - 1);
            jobs_tbl[i].cmd[MAXLINE - 1] = 0;
            return jobs_tbl[i].job_id;
        }
    }
    return -1;
}

static int jobs_find_by_id(int id)
{
    for (int i = 0; i < MAXJOBS; i++)
        if (jobs_tbl[i].job_id == id)
            return i;
    return -1;
}

static int jobs_find_last(void)
{
    int best_idx = -1, best_id = 0;
    for (int i = 0; i < MAXJOBS; i++) {
        if (jobs_tbl[i].job_id > best_id) {
            best_id = jobs_tbl[i].job_id;
            best_idx = i;
        }
    }
    return best_idx;
}

static void jobs_remove(int idx)
{
    jobs_tbl[idx].job_id = 0;
    jobs_tbl[idx].pid    = 0;
    jobs_tbl[idx].cmd[0] = 0;
}

/* Reap any background jobs that have finished and announce them.
 * Called at every prompt cycle. Uses non-blocking waitnh so the
 * prompt isn't delayed while jobs are still running. */
static void jobs_reap(void)
{
    for (;;) {
        int st;
        int pid = waitnh(&st);
        if (pid <= 0)
            return;
        for (int i = 0; i < MAXJOBS; i++) {
            if (jobs_tbl[i].job_id && jobs_tbl[i].pid == pid) {
                printf("[%d]+ Done    %s\n",
                       jobs_tbl[i].job_id, jobs_tbl[i].cmd);
                jobs_remove(i);
                break;
            }
        }
    }
}

/* ---- Command history ---- */
static char history[HISTSIZE][MAXLINE];
static int hist_count;   /* Total commands stored */

static void hist_add(const char *cmd)
{
    if (cmd[0] == 0) return;
    /* Don't add duplicates of the last command */
    if (hist_count > 0 &&
        strcmp(history[(hist_count - 1) % HISTSIZE], cmd) == 0)
        return;
    strcpy(history[hist_count % HISTSIZE], cmd);
    hist_count++;
}

static char *try_complete(char *buf, int *pp, int max);

/*
 * readline_cooked - Read from fd 0 for telnet/socket sessions.
 *
 * The server handles all echo (IAC WILL ECHO is sent at connect).
 * The client is in character-at-a-time mode, sending each keystroke
 * immediately. Enter sends CR (0x0D), possibly followed by NUL or LF.
 */

/* Redraw prompt + full buffer, position cursor at col `cur`. */
static void cooked_redraw(const char *prompt, const char *buf,
                          int len, int cur)
{
    write(1, "\r", 1);
    write(1, prompt, strlen(prompt));
    write(1, buf, len);
    write(1, "\x1b[K", 3);      /* clear to end of line */
    /* Move cursor back to the right position. */
    int back = len - cur;
    if (back > 0) {
        char esc[12];
        int n = snprintf(esc, sizeof(esc), "\x1b[%dD", back);
        write(1, esc, n);
    }
}

static char *
readline_cooked(char *buf, int max)
{
    int pos = 0;    /* cursor position */
    int len = 0;    /* buffer length */
    int hist_pos = hist_count;
    char saved[MAXLINE] = {0};
    int saved_valid = 0;

    memset(buf, 0, max);

    char prompt[16];
    strcpy(prompt, "$ ");

    for (;;) {
        char c;
        int n = read(0, &c, 1);
        if (n < 0) return NULL;
        if (n == 0) {
            if (len == 0) return NULL;
            buf[len] = 0;
            return buf;
        }

        if (c == 0) continue;

        if (c == '\r' || c == '\n') {
            write(1, "\r\n", 2);
            buf[len] = 0;
            return buf;
        }
        if (c == 3) {           /* Ctrl-C */
            pos = len = 0;
            buf[0] = 0;
            write(1, "^C\r\n", 4);
            cooked_redraw(prompt, buf, len, pos);
            continue;
        }
        if (c == 4) {           /* Ctrl-D */
            if (len == 0) return NULL;
            buf[len] = 0;
            return buf;
        }
        if (c == 21) {          /* Ctrl-U: kill line */
            pos = len = 0;
            buf[0] = 0;
            cooked_redraw(prompt, buf, len, pos);
            continue;
        }
        if (c == '\b' || c == 0x7F) {  /* Backspace */
            if (pos > 0) {
                memmove(buf + pos - 1, buf + pos, len - pos);
                pos--;
                len--;
                buf[len] = 0;
                cooked_redraw(prompt, buf, len, pos);
            }
            continue;
        }
        if (c == '\t') {        /* Tab: filename completion */
            buf[len] = 0;
            try_complete(buf, &pos, max);
            buf[pos] = 0;  /* try_complete doesn't null-terminate */
            len = pos;
            cooked_redraw(prompt, buf, len, pos);
            continue;
        }
        if (c == 0x1B) {        /* ESC -- arrow key sequence */
            char c2;
            if (read(0, &c2, 1) != 1 || c2 != '[') continue;
            char c3;
            if (read(0, &c3, 1) != 1) continue;

            if (c3 == 'A') {    /* Up arrow -- history */
                if (hist_pos <= 0 || hist_pos <= hist_count - HISTSIZE)
                    continue;
                if (hist_pos == hist_count && !saved_valid) {
                    buf[len] = 0;
                    strcpy(saved, buf);
                    saved_valid = 1;
                }
                hist_pos--;
                strcpy(buf, history[hist_pos % HISTSIZE]);
                pos = len = strlen(buf);
                cooked_redraw(prompt, buf, len, pos);
                continue;
            }
            if (c3 == 'B') {    /* Down arrow -- history */
                if (hist_pos >= hist_count) continue;
                hist_pos++;
                if (hist_pos == hist_count) {
                    if (saved_valid) {
                        strcpy(buf, saved);
                        saved_valid = 0;
                    } else {
                        buf[0] = 0;
                    }
                } else {
                    strcpy(buf, history[hist_pos % HISTSIZE]);
                }
                pos = len = strlen(buf);
                cooked_redraw(prompt, buf, len, pos);
                continue;
            }
            if (c3 == 'C') {    /* Right arrow */
                if (pos < len) {
                    pos++;
                    write(1, "\x1b[C", 3);
                }
                continue;
            }
            if (c3 == 'D') {    /* Left arrow */
                if (pos > 0) {
                    pos--;
                    write(1, "\x1b[D", 3);
                }
                continue;
            }
            if (c3 == 'H') {    /* Home */
                pos = 0;
                cooked_redraw(prompt, buf, len, pos);
                continue;
            }
            if (c3 == 'F') {    /* End */
                pos = len;
                cooked_redraw(prompt, buf, len, pos);
                continue;
            }
            /* Extended: \e[N~ */
            if (c3 >= '0' && c3 <= '9') {
                char c4;
                if (read(0, &c4, 1) != 1) continue;
                if (c3 == '1' && c4 == '~') { pos = 0; cooked_redraw(prompt, buf, len, pos); }
                if (c3 == '4' && c4 == '~') { pos = len; cooked_redraw(prompt, buf, len, pos); }
                if (c3 == '3' && c4 == '~') {  /* Delete */
                    if (pos < len) {
                        memmove(buf + pos, buf + pos + 1, len - pos - 1);
                        len--;
                        buf[len] = 0;
                        cooked_redraw(prompt, buf, len, pos);
                    }
                }
                continue;
            }
            continue;
        }

        /* Printable character -- insert at cursor position. */
        if (c >= 32 && c < 127 && len < max - 1) {
            memmove(buf + pos + 1, buf + pos, len - pos);
            buf[pos] = c;
            pos++;
            len++;
            buf[len] = 0;
            /* If cursor is at end, just echo the char. Otherwise redraw. */
            if (pos == len) {
                write(1, &c, 1);
            } else {
                cooked_redraw(prompt, buf, len, pos);
            }
        }
    }
}

static int is_whitespace(char c);   /* defined further down */

/* ---- Tab completion -------------------------------------------- *
 *
 * try_complete is invoked when the user hits TAB in readline. It
 * looks at the current line buffer up to `pos`, finds the
 * whitespace-delimited word the cursor is sitting at the end of,
 * splits it into a directory part (everything up to the last `/`,
 * or "." if there is no slash) and a leaf prefix, opens the
 * directory, and walks its entries.
 *
 *   - Zero matches: nothing happens (silent -- no beep on this tty).
 *   - Exactly one match: the missing tail is appended to `buf` /
 *     echoed to the terminal. Directories get a trailing `/` and
 *     no extra space; files get a trailing space.
 *   - More than one match: print all candidates on a fresh line
 *     and redraw the prompt + the unchanged input. The longest
 *     common prefix among the matches is also appended to `buf`
 *     so a second TAB after disambiguation can finish the job.
 *
 * The completion target is the *last* whitespace-delimited word,
 * which means TAB completes both command names (when they're at
 * the start of the line -- relative names get matched against the
 * cwd) and arguments. There is no special-casing of /bin/ for
 * commands; if you want to complete `e` to `echo` you'd do it
 * after `cd /bin`. The shell's existing /bin search at exec time
 * still works regardless.
 */

static int min_int(int a, int b) { return a < b ? a : b; }

/* Walks `buf[0..pos)` from the beginning, tracking single-/double-
 * quote state and `\<char>` escapes, and returns the offset just
 * past the most recent UNQUOTED whitespace. That's the start of
 * the trailing word the user is currently typing -- and unlike a
 * naive "scan back to space" it correctly skips over spaces that
 * the user has escaped or quoted (so `cat my\ doc` is a single
 * word starting at the `m`, and `cat 'foo bar` is one word
 * starting at the opening quote). */
static int word_start(const char *buf, int pos)
{
    int ws = 0;
    int in_single = 0, in_double = 0;
    for (int i = 0; i < pos; i++) {
        char c = buf[i];
        if (in_single) {
            if (c == '\'') in_single = 0;
        } else if (in_double) {
            if (c == '\\' && i + 1 < pos) i++;
            else if (c == '"') in_double = 0;
        } else {
            if (c == '\\' && i + 1 < pos) {
                i++;                            /* swallow escaped byte */
            } else if (c == '\'') {
                in_single = 1;
            } else if (c == '"') {
                in_double = 1;
            } else if (is_whitespace(c)) {
                ws = i + 1;
            }
        }
    }
    return ws;
}

/* Decode the word `buf[wstart..pos)` into a literal prefix string
 * and report which quoting style (if any) is currently in effect.
 *   quote_kind == 0: unquoted, backslash escapes are honoured
 *   quote_kind == 1: single-quoted, the leading `'` is stripped
 *                    and bytes are taken verbatim until end-of-input
 *                    or the closing `'`
 *   quote_kind == 2: double-quoted, leading `"` stripped, escapes honoured
 * `prefix` must be at least pos-wstart+1 bytes. */
static void decode_word(const char *buf, int wstart, int pos,
                        char *prefix, int *quote_kind)
{
    int oi = 0;
    int i = wstart;
    *quote_kind = 0;
    if (i < pos && buf[i] == '\'') {
        *quote_kind = 1;
        i++;
        while (i < pos && buf[i] != '\'')
            prefix[oi++] = buf[i++];
    } else if (i < pos && buf[i] == '"') {
        *quote_kind = 2;
        i++;
        while (i < pos && buf[i] != '"') {
            if (buf[i] == '\\' && i + 1 < pos) i++;
            prefix[oi++] = buf[i++];
        }
    } else {
        while (i < pos) {
            if (buf[i] == '\\' && i + 1 < pos) i++;
            prefix[oi++] = buf[i++];
        }
    }
    prefix[oi] = 0;
}

static int needs_escape(char c)
{
    return c == ' ' || c == '\t' || c == '&' || c == '|' ||
           c == '>' || c == '<' || c == '\'' || c == '"' || c == '\\';
}

/* Append one decoded character of the matched filename to `buf`,
 * encoded for the active quoting style, echoing it to the
 * terminal. Returns the new pos, or -1 if there's no room. */
static int emit_completion_char(char *buf, int pos, int max,
                                int quote_kind, char ch)
{
    if (quote_kind == 0 && needs_escape(ch)) {
        if (pos + 2 >= max) return -1;
        buf[pos++] = '\\';
        write(1, "\\", 1);
        buf[pos++] = ch;
        write(1, &ch, 1);
        return pos;
    }
    if (quote_kind == 2 && (ch == '"' || ch == '\\' || ch == '$')) {
        if (pos + 2 >= max) return -1;
        buf[pos++] = '\\';
        write(1, "\\", 1);
        buf[pos++] = ch;
        write(1, &ch, 1);
        return pos;
    }
    /* In single-quoted mode, anything except `'` is literal; we
       can't represent a literal `'` inside single quotes at all,
       so just give up and emit verbatim -- the user will see the
       broken result and can correct it. */
    if (pos + 1 >= max) return -1;
    buf[pos++] = ch;
    write(1, &ch, 1);
    return pos;
}

static char *try_complete(char *buf, int *pp, int max)
{
    int pos = *pp;
    int wstart = word_start(buf, pos);
    int wlen = pos - wstart;
    if (wlen >= 200) return buf;            /* word too long */

    /* Decode the typed word into a literal prefix string and figure
       out which (if any) quoting style is currently in effect. */
    char decoded[256];
    int  quote_kind;
    decode_word(buf, wstart, pos, decoded, &quote_kind);

    /* Split the decoded prefix on the last `/` into a directory
       path to opendir and a leaf prefix to match against. */
    char dirpath[256];
    char prefix[DIRSIZ + 1];
    int dlen = strlen(decoded);
    int slash = -1;
    for (int i = dlen - 1; i >= 0; i--) {
        if (decoded[i] == '/') { slash = i; break; }
    }
    if (slash < 0) {
        strcpy(dirpath, ".");
        if (dlen > DIRSIZ) return buf;
        memmove(prefix, decoded, dlen);
        prefix[dlen] = 0;
    } else if (slash == 0) {
        strcpy(dirpath, "/");
        int n = dlen - 1;
        if (n > DIRSIZ) return buf;
        memmove(prefix, decoded + 1, n);
        prefix[n] = 0;
    } else {
        if (slash >= (int)sizeof(dirpath)) return buf;
        memmove(dirpath, decoded, slash);
        dirpath[slash] = 0;
        int n = dlen - slash - 1;
        if (n > DIRSIZ) return buf;
        memmove(prefix, decoded + slash + 1, n);
        prefix[n] = 0;
    }

    DIR *d = opendir(dirpath);
    if (!d) return buf;

    /* First pass: count matches and remember the first one. */
    int prelen = strlen(prefix);
    char first[DIRSIZ + 1] = {0};
    int  first_isdir = 0;
    int  matches = 0;

    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->inum == 0)
            continue;
        char name[DIRSIZ + 1];
        int i;
        for (i = 0; i < DIRSIZ && de->name[i]; i++)
            name[i] = de->name[i];
        name[i] = 0;
        if (strncmp(name, prefix, prelen) != 0)
            continue;
        matches++;
        if (matches == 1) {
            strcpy(first, name);
            char childpath[400];
            if (dirpath[0] == '/' && dirpath[1] == 0)
                snprintf(childpath, sizeof(childpath), "/%s", name);
            else
                snprintf(childpath, sizeof(childpath), "%s/%s",
                         dirpath, name);
            struct stat st;
            if (stat(childpath, &st) == 0 && st.type == T_DIR)
                first_isdir = 1;
        }
    }
    closedir(d);

    if (matches == 0)
        return buf;

    if (matches == 1) {
        /* Emit the missing suffix one char at a time so each char
           goes through the per-quote-style escape encoder. */
        int firstlen = strlen(first);
        for (int i = prelen; i < firstlen; i++) {
            int np = emit_completion_char(buf, pos, max, quote_kind,
                                          first[i]);
            if (np < 0) { *pp = pos; return buf; }
            pos = np;
        }
        /* Close any active quote, then a trailing `/` for dirs or
           ` ` for files. Directories DON'T get the closing quote so
           the user can keep tabbing into the path. */
        if (!first_isdir) {
            if (quote_kind == 1 && pos < max - 1) {
                buf[pos++] = '\'';
                write(1, "'", 1);
            } else if (quote_kind == 2 && pos < max - 1) {
                buf[pos++] = '"';
                write(1, "\"", 1);
            }
        }
        char tail = first_isdir ? '/' : ' ';
        if (pos < max - 1) {
            buf[pos++] = tail;
            write(1, &tail, 1);
        }
        *pp = pos;
        return buf;
    }

    /* Multiple matches. Compute the longest common prefix across
       all of them, then list them all on a new line and redraw. */
    char lcp[DIRSIZ + 1];
    int lcp_valid = 0;
    int lcp_len = 0;

    d = opendir(dirpath);
    if (!d) return buf;

    write(1, "\n", 1);
    while ((de = readdir(d)) != NULL) {
        if (de->inum == 0) continue;
        char name[DIRSIZ + 1];
        int i;
        for (i = 0; i < DIRSIZ && de->name[i]; i++)
            name[i] = de->name[i];
        name[i] = 0;
        if (strncmp(name, prefix, prelen) != 0)
            continue;

        write(1, name, strlen(name));
        write(1, "  ", 2);

        if (!lcp_valid) {
            strcpy(lcp, name);
            lcp_len = strlen(lcp);
            lcp_valid = 1;
        } else {
            int nl = strlen(name);
            int m = min_int(lcp_len, nl);
            int j = 0;
            while (j < m && lcp[j] == name[j]) j++;
            lcp_len = j;
            lcp[lcp_len] = 0;
        }
    }
    closedir(d);
    write(1, "\n", 1);

    /* Redraw the prompt and the existing input. */
    write(1, "$ ", 2);
    write(1, buf, pos);

    /* Append any newly-disambiguated common prefix beyond what the
       user typed, encoded per quote style. */
    if (lcp_valid && lcp_len > prelen) {
        for (int i = prelen; i < lcp_len; i++) {
            int np = emit_completion_char(buf, pos, max, quote_kind,
                                          lcp[i]);
            if (np < 0) break;
            pos = np;
        }
    }

    *pp = pos;
    return buf;
}

/*
 * readline - Read a line with history support via term_getc().
 *            Handles: printable chars, backspace, Enter, Up/Down arrows.
 *            Returns NULL on EOF (Ctrl-D on empty line).
 */
static char *
readline(char *buf, int max)
{
    int pos = 0;
    int hist_pos = hist_count;  /* Points past the end = current input */
    char saved[MAXLINE] = {0};  /* Saves current input when browsing history */
    int saved_valid = 0;

    buf[0] = 0;

    for (;;) {
        int c = term_getc();
        if (c < 0) return NULL;

        if (c == '\n' || c == '\r') {
            write(1, "\n", 1);
            buf[pos] = 0;
            return buf;
        }

        if (c == 4) {  /* Ctrl-D */
            if (pos == 0) return NULL;
            continue;
        }

        if (c == '\b' || c == 0x7F) {  /* Backspace */
            if (pos > 0) {
                int len = strlen(buf);
                /* Remove char at pos-1, shift tail left */
                for (int i = pos - 1; i < len; i++)
                    buf[i] = buf[i + 1];
                pos--;
                /* Redraw: move back, print from pos, space over old last char */
                write(1, "\b", 1);
                int tail = len - pos - 1;
                if (tail > 0)
                    write(1, buf + pos, tail);
                write(1, " ", 1);
                /* Move cursor back to pos */
                for (int i = 0; i <= tail; i++)
                    write(1, "\x1b[D", 3);
            }
            continue;
        }

        if (c == 21) {  /* Ctrl-U: kill line */
            while (pos > 0) {
                pos--;
                write(1, "\b \b", 3);
            }
            buf[0] = 0;
            continue;
        }

        if (c == '\t') {  /* TAB: filename completion */
            buf[pos] = 0;
            try_complete(buf, &pos, max);
            continue;
        }

        if (c == 27) {  /* ESC -- start of arrow key sequence */
            int c2 = term_getc();
            if (c2 != '[') continue;
            int c3 = term_getc();

            if (c3 == 'A') {  /* Up arrow */
                if (hist_pos <= 0 || hist_pos <= hist_count - HISTSIZE)
                    continue;
                /* Save current input on first up-press */
                if (hist_pos == hist_count && !saved_valid) {
                    buf[pos] = 0;
                    strcpy(saved, buf);
                    saved_valid = 1;
                }
                hist_pos--;
                /* Clear current line on screen */
                while (pos > 0) { write(1, "\b \b", 3); pos--; }
                /* Copy history entry to buffer */
                strcpy(buf, history[hist_pos % HISTSIZE]);
                pos = strlen(buf);
                write(1, buf, pos);
                continue;
            }

            if (c3 == 'B') {  /* Down arrow */
                if (hist_pos >= hist_count)
                    continue;
                hist_pos++;
                /* Clear current line */
                while (pos > 0) { write(1, "\b \b", 3); pos--; }
                if (hist_pos == hist_count) {
                    /* Restore saved input */
                    if (saved_valid) {
                        strcpy(buf, saved);
                        saved_valid = 0;
                    } else {
                        buf[0] = 0;
                    }
                } else {
                    strcpy(buf, history[hist_pos % HISTSIZE]);
                }
                pos = strlen(buf);
                write(1, buf, pos);
                continue;
            }

            if (c3 == 'C') {  /* Right arrow */
                if (pos < (int)strlen(buf)) {
                    write(1, "\x1b[C", 3);
                    pos++;
                }
                continue;
            }

            if (c3 == 'D') {  /* Left arrow */
                if (pos > 0) {
                    write(1, "\x1b[D", 3);
                    pos--;
                }
                continue;
            }

            if (c3 == '3') {  /* Delete key: ESC [ 3 ~ */
                int c4 = term_getc();
                if (c4 == '~') {
                    int len = strlen(buf);
                    if (pos < len) {
                        for (int i = pos; i < len; i++)
                            buf[i] = buf[i + 1];
                        int tail = len - pos - 1;
                        if (tail > 0)
                            write(1, buf + pos, tail);
                        write(1, " ", 1);
                        for (int i = 0; i <= tail; i++)
                            write(1, "\x1b[D", 3);
                    }
                }
                continue;
            }

            continue;
        }

        /* Regular printable character */
        if (c >= 32 && c < 127) {
            int len = strlen(buf);
            if (len >= max - 1) continue;
            /* Insert at pos (shift tail right) */
            for (int i = len; i > pos; i--)
                buf[i] = buf[i - 1];
            buf[pos] = c;
            buf[len + 1] = 0;
            /* Redraw from pos to end */
            write(1, buf + pos, len + 1 - pos);
            pos++;
            /* Move cursor back to pos */
            int tail = len + 1 - pos;
            for (int i = 0; i < tail; i++)
                write(1, "\x1b[D", 3);
        }
    }
}

static char whitespace[] = " \t\r\n";

static int
is_whitespace(char c)
{
    for (char *p = whitespace; *p; p++)
        if (c == *p) return 1;
    return 0;
}

/* ---- Quoting / escaping ----------------------------------------- *
 *
 * The tokeniser below splits on real whitespace and on the unquoted
 * shell metacharacters &, |, >, <. To support arguments that contain
 * any of those bytes literally we run a preprocessing pass over the
 * line that:
 *   - strips matching ' or " pairs
 *   - honours \<char> as a literal one-character escape
 *   - rewrites every byte that lived inside quotes (or after a
 *     backslash) into a sentinel value in the 0x01..0x06 range
 *
 * After parse_cmd has finished tokenising on the now-quote-free
 * line we walk each token and put the literal characters back via
 * sh_unsentinel. None of the existing tokenising code needs to
 * know that quoting exists.
 */
#define SH_S_SPACE  0x01
#define SH_S_TAB    0x02
#define SH_S_AMP    0x03
#define SH_S_PIPE   0x04
#define SH_S_GT     0x05
#define SH_S_LT     0x06

static char sentinel_for(char c)
{
    switch (c) {
    case ' ':  return SH_S_SPACE;
    case '\t': return SH_S_TAB;
    case '&':  return SH_S_AMP;
    case '|':  return SH_S_PIPE;
    case '>':  return SH_S_GT;
    case '<':  return SH_S_LT;
    default:   return c;
    }
}

static char from_sentinel(char c)
{
    switch (c) {
    case SH_S_SPACE: return ' ';
    case SH_S_TAB:   return '\t';
    case SH_S_AMP:   return '&';
    case SH_S_PIPE:  return '|';
    case SH_S_GT:    return '>';
    case SH_S_LT:    return '<';
    default:         return c;
    }
}

/* Walk the line in place, removing quote characters and backslash
 * escapes, replacing every protected metacharacter with its
 * sentinel byte. Output is always shorter than or equal to input
 * so the in-place rewrite is safe. */
static void quote_strip(char *line)
{
    char *r = line;
    char *w = line;
    while (*r) {
        if (*r == '\\' && r[1]) {
            r++;
            *w++ = sentinel_for(*r++);
        } else if (*r == '\'') {
            r++;
            while (*r && *r != '\'') {
                *w++ = sentinel_for(*r);
                r++;
            }
            if (*r == '\'') r++;
        } else if (*r == '"') {
            r++;
            while (*r && *r != '"') {
                if (*r == '\\' && r[1]) {
                    r++;
                    *w++ = sentinel_for(*r++);
                } else {
                    *w++ = sentinel_for(*r);
                    r++;
                }
            }
            if (*r == '"') r++;
        } else {
            *w++ = *r++;
        }
    }
    *w = 0;
}

/* Convert any sentinel bytes in `s` back to the literal characters
 * they stand in for. Stops at the first NUL. */
static void sh_unsentinel(char *s)
{
    if (!s) return;
    for (; *s; s++)
        *s = from_sentinel(*s);
}

/* Skip whitespace, return pointer to next token start (or end of string) */
static char *
skip_ws(char *s)
{
    while (*s && is_whitespace(*s)) s++;
    return s;
}

/* Find end of current token */
static char *
skip_token(char *s)
{
    while (*s && !is_whitespace(*s) && *s != '|' && *s != '>' && *s != '<')
        s++;
    return s;
}

/* Parse one simple command (no pipes). Returns pointer past the command. */
static int out_append;  /* Set by parse_cmd when >> is used */

static char *
parse_cmd(char *line, char **argv, int *argc, char **infile, char **outfile)
{
    *argc = 0;
    *infile = *outfile = NULL;
    out_append = 0;

    char *s = skip_ws(line);

    while (*s && *s != '|') {
        if (*s == '>') {
            s++;
            if (*s == '>') { out_append = 1; s++; }
            s = skip_ws(s);
            *outfile = s;
            s = skip_token(s);
            if (*s) *s++ = 0;
            sh_unsentinel(*outfile);
        } else if (*s == '<') {
            s = skip_ws(s + 1);
            *infile = s;
            s = skip_token(s);
            if (*s) *s++ = 0;
            sh_unsentinel(*infile);
        } else {
            if (*argc < MAXARGS) {
                argv[*argc] = s;
                (*argc)++;
            }
            s = skip_token(s);
            if (*s) *s++ = 0;
            if (*argc > 0)
                sh_unsentinel(argv[*argc - 1]);
        }
        s = skip_ws(s);
    }

    /* Always NULL-terminate argv, even if we hit MAXARGS. argv has
       MAXARGS+1 slots, so this index is valid. */
    if (*argc > MAXARGS)
        *argc = MAXARGS;
    argv[*argc] = NULL;

    return s;
}

static void runcmd(char *line, int bg);
static void dispatch_line(char *line);

/* Expand $? in a command line */
static void
expand_vars(const char *in, char *out, int outsz)
{
    int ei = 0;
    for (int i = 0; in[i] && ei < outsz - 12; i++) {
        if (in[i] == '$' && in[i+1] == '?') {
            char num[12];
            sprintf(num, "%d", last_status);
            for (int j = 0; num[j]; j++)
                out[ei++] = num[j];
            i++;
        } else {
            out[ei++] = in[i];
        }
    }
    out[ei] = 0;
}

/*
 * is_script - Check if a file is a shell script (.sh extension or #!/bin/sh).
 */
static int
is_script(const char *path)
{
    /* Check .sh extension */
    int len = strlen(path);
    if (len >= 3 && strcmp(path + len - 3, ".sh") == 0)
        return 1;
    /* Check shebang */
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    char hdr[10] = {0};
    read(fd, hdr, 9);
    close(fd);
    if (hdr[0] == '#' && hdr[1] == '!')
        return 1;
    return 0;
}

/*
 * run_script - Execute a shell script by reading lines and running each.
 */
static void
run_script(const char *path)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        printf("sh: cannot open %s\n", path);
        return;
    }

    char line[MAXLINE];
    int pos = 0;
    char c;

    while (read(fd, &c, 1) == 1) {
        if (c == '\n' || c == '\r') {
            line[pos] = 0;
            if (pos > 0 && line[0] != '#') {
                char expanded[MAXLINE];
                expand_vars(line, expanded, MAXLINE);
                dispatch_line(expanded);
            }
            pos = 0;
        } else if (pos < MAXLINE - 1) {
            line[pos++] = c;
        }
    }
    if (pos > 0) {
        line[pos] = 0;
        if (line[0] != '#') {
            char expanded[MAXLINE];
            expand_vars(line, expanded, MAXLINE);
            dispatch_line(expanded);
        }
    }
    close(fd);
}

/* Detect a trailing `&` (allowing whitespace before/after) and strip
 * it. Returns 1 if the command should run in background. */
static int
strip_background(char *line)
{
    int n = strlen(line);
    while (n > 0 && (line[n-1] == ' ' || line[n-1] == '\t' ||
                     line[n-1] == '\n' || line[n-1] == '\r'))
        line[--n] = 0;
    if (n > 0 && line[n-1] == '&') {
        line[--n] = 0;
        while (n > 0 && (line[n-1] == ' ' || line[n-1] == '\t'))
            line[--n] = 0;
        return 1;
    }
    return 0;
}

/* ---- Glob expansion (? and *) ---- */

/* Match a pattern against a name. ? matches one char, * matches any string. */
static int glob_match(const char *pat, const char *name)
{
    while (*pat) {
        if (*pat == '*') {
            pat++;
            if (*pat == 0) return 1;  /* trailing * matches everything */
            while (*name) {
                if (glob_match(pat, name)) return 1;
                name++;
            }
            return 0;
        }
        if (*pat == '?') {
            if (*name == 0) return 0;
            pat++; name++;
            continue;
        }
        if (*pat != *name) return 0;
        pat++; name++;
    }
    return (*name == 0);
}

/* Check if a string contains glob characters */
static int has_glob(const char *s)
{
    for (; *s; s++)
        if (*s == '*' || *s == '?') return 1;
    return 0;
}

/* Expand glob patterns in argv. Returns new argc.
   Uses static storage for expanded argument strings. */
static char  glob_strs[MAXARGS][MAXLINE];
static char *glob_argv[MAXARGS + 1];

static int expand_globs(char **argv, int argc)
{
    int out = 0;

    for (int i = 0; i < argc && out < MAXARGS; i++) {
        if (!has_glob(argv[i])) {
            glob_argv[out++] = argv[i];
            continue;
        }

        /* Split into directory + pattern */
        char dir[MAXLINE], pat[MAXLINE];
        const char *slash = 0;
        for (const char *p = argv[i]; *p; p++)
            if (*p == '/') slash = p;

        if (slash) {
            int dlen = slash - argv[i] + 1;
            memcpy(dir, argv[i], dlen);
            dir[dlen] = 0;
            strcpy(pat, slash + 1);
        } else {
            strcpy(dir, ".");
            strcpy(pat, argv[i]);
        }

        /* Read directory and match */
        int fd = open(dir, O_RDONLY);
        if (fd < 0) {
            glob_argv[out++] = argv[i];  /* no match, keep as-is */
            continue;
        }

        int matched = 0;
        struct dirent de;
        while (read(fd, &de, sizeof(de)) == sizeof(de)) {
            if (de.inum == 0) continue;
            char name[DIRSIZ + 1];
            int n = 0;
            while (n < DIRSIZ && de.name[n]) { name[n] = de.name[n]; n++; }
            name[n] = 0;
            if (name[0] == '.' && pat[0] != '.') continue;  /* skip hidden */
            if (glob_match(pat, name) && out < MAXARGS) {
                if (slash) {
                    joinpath(glob_strs[out], MAXLINE, dir, name);
                } else {
                    strcpy(glob_strs[out], name);
                }
                glob_argv[out] = glob_strs[out];
                out++;
                matched++;
            }
        }
        close(fd);

        if (matched == 0)
            glob_argv[out++] = argv[i];  /* no match, keep pattern */
    }

    glob_argv[out] = 0;
    /* Copy back to original argv */
    for (int i = 0; i <= out; i++)
        argv[i] = glob_argv[i];
    return out;
}

static void
runcmd(char *line, int bg)
{
    char *argv[MAXARGS + 1];
    int argc;
    char *infile, *outfile;

    /* Check for pipe */
    char *pipe_pos = strchr(line, '|');

    if (pipe_pos) {
        /* Background pipelines: wrap the entire pipe in one extra
           fork so the shell only has to track a single pid. The
           wrapper child runs the pipeline in foreground (waits on
           both halves) and exits when both are done. */
        if (bg) {
            char saved[MAXLINE];
            strncpy(saved, line, MAXLINE - 1);
            saved[MAXLINE - 1] = 0;
            sh_unsentinel(saved);   /* clean up display */
            int wpid = fork();
            if (wpid == 0) {
                runcmd(line, 0);
                exit(0);
            }
            if (wpid > 0) {
                int id = jobs_add(wpid, saved);
                printf("[%d] %d\n", id, wpid);
            } else {
                printf("sh: fork failed\n");
            }
            return;
        }

        /* Split at pipe */
        *pipe_pos = 0;
        char *left = line;
        char *right = pipe_pos + 1;

        int pfd[2];
        if (pipe(pfd) < 0) {
            printf("sh: pipe failed\n");
            return;
        }

        /* Left side of pipe */
        if (fork() == 0) {
            close(1);
            dup(pfd[1]);
            close(pfd[0]);
            close(pfd[1]);
            runcmd(left, 0);
            exit(0);
        }

        /* Right side of pipe */
        if (fork() == 0) {
            close(0);
            dup(pfd[0]);
            close(pfd[0]);
            close(pfd[1]);
            runcmd(right, 0);
            exit(0);
        }

        close(pfd[0]);
        close(pfd[1]);
        wait();
        wait();
        return;
    }

    /* No pipe -- simple command */
    parse_cmd(line, argv, &argc, &infile, &outfile);

    if (argc == 0)
        return;

    /* Expand glob patterns (*, ?) in arguments */
    argc = expand_globs(argv, argc);

    /* Builtins */
    if (strcmp(argv[0], "exit") == 0 || strcmp(argv[0], "logout") == 0) {
        int code = (argc >= 2) ? atoi(argv[1]) : last_status;
        exit(code);
    }
    if (strcmp(argv[0], "cd") == 0) {
        if (argc < 2)
            printf("usage: cd dir\n");
        else if (chdir(argv[1]) < 0)
            printf("cd: cannot cd %s\n", argv[1]);
        return;
    }
    if (strcmp(argv[0], "export") == 0) {
        if (argc < 2) {
            printf("usage: export NAME=VALUE\n");
        } else {
            char *eq = strchr(argv[1], '=');
            if (eq) {
                *eq = 0;
                setenv(argv[1], eq + 1);
                *eq = '=';
            } else {
                printf("export: missing '='\n");
            }
        }
        return;
    }
    if (strcmp(argv[0], "env") == 0) {
        char **e = environ_get();
        for (int i = 0; e[i]; i++)
            printf("%s\n", e[i]);
        return;
    }
    if (strcmp(argv[0], "jobs") == 0) {
        int any = 0;
        for (int i = 0; i < MAXJOBS; i++) {
            if (jobs_tbl[i].job_id) {
                printf("[%d] %d Running %s\n",
                       jobs_tbl[i].job_id, jobs_tbl[i].pid,
                       jobs_tbl[i].cmd);
                any = 1;
            }
        }
        if (!any)
            printf("(no jobs)\n");
        return;
    }
    if (strcmp(argv[0], "fg") == 0) {
        int idx;
        if (argc >= 2) {
            int id = atoi(argv[1][0] == '%' ? argv[1] + 1 : argv[1]);
            idx = jobs_find_by_id(id);
            if (idx < 0) {
                printf("fg: %s: no such job\n", argv[1]);
                return;
            }
        } else {
            idx = jobs_find_last();
            if (idx < 0) {
                printf("fg: no current job\n");
                return;
            }
        }
        int pid = jobs_tbl[idx].pid;
        printf("%s\n", jobs_tbl[idx].cmd);
        /* Claim the resumed job as the terminal's foreground process
           so Ctrl-C reaches it. Without this, console_fg_pid is still
           whatever it was before (typically the shell), and a signal
           from the keyboard would go to the shell rather than the
           job we just brought forward. The shell will reclaim
           foreground itself on its next readraw. */
        if (interactive) setfgpid(pid);
        settty(pid);
        /* Block until the foregrounded job exits, then drop it from
           the table. waitpid loops on wait2 internally so it'll skip
           past any *other* zombies that show up first. */
        waitpid(pid, &last_status, 0);
        settty(getpid());
        jobs_remove(idx);
        return;
    }
    if (strcmp(argv[0], "bg") == 0) {
        /* No SIGSTOP/SIGCONT support yet, so there are never any
           stopped jobs to resume. Print the standard message so
           scripts that probe for it get a sensible response. */
        printf("bg: no stopped jobs\n");
        return;
    }
    if (strcmp(argv[0], "kill") == 0) {
        /* Usage: kill [-N | -SIGNAME] PID|%JOB ...
         *
         * Default signal is SIGTERM. The leading flag (if any)
         * accepts either a numeric signal (-9, -15) or one of the
         * common names (-INT, -TERM, -KILL, -HUP, -QUIT). PID args
         * may be a literal pid or %N to look up a shell background
         * job by id. */
        int sig = SIGTERM;
        int i = 1;
        if (i < argc && argv[i][0] == '-') {
            const char *s = argv[i] + 1;
            if      (strcmp(s, "INT")  == 0) sig = SIGINT;
            else if (strcmp(s, "TERM") == 0) sig = SIGTERM;
            else if (strcmp(s, "KILL") == 0) sig = SIGKILL;
            else if (strcmp(s, "HUP")  == 0) sig = SIGHUP;
            else if (strcmp(s, "QUIT") == 0) sig = SIGQUIT;
            else if (s[0] >= '0' && s[0] <= '9') sig = atoi(s);
            else {
                printf("kill: unknown signal %s\n", argv[i]);
                return;
            }
            i++;
        }
        if (i >= argc) {
            printf("usage: kill [-SIG] PID|%%JOB ...\n");
            return;
        }
        for (; i < argc; i++) {
            int pid;
            if (argv[i][0] == '%') {
                int id = atoi(argv[i] + 1);
                int idx = jobs_find_by_id(id);
                if (idx < 0) {
                    printf("kill: %s: no such job\n", argv[i]);
                    continue;
                }
                pid = jobs_tbl[idx].pid;
            } else {
                pid = atoi(argv[i]);
                if (pid <= 0) {
                    printf("kill: %s: invalid pid\n", argv[i]);
                    continue;
                }
            }
            if (kill(pid, sig) < 0)
                printf("kill: %d: no such process\n", pid);
        }
        return;
    }

    /* Shell script execution: "sh script.sh" or "script.sh" */
    if (strcmp(argv[0], "sh") == 0 && argc >= 2) {
        run_script(argv[1]);
        return;
    }
    if (is_script(argv[0])) {
        run_script(argv[0]);
        return;
    }
    /* Also check /bin path */
    if (argv[0][0] != '/') {
        char spath[64];
        snprintf(spath, sizeof(spath), "/bin/%s", argv[0]);
        if (is_script(spath)) {
            run_script(spath);
            return;
        }
    }

    /* Fork and exec */
    int pid = fork();
    if (pid == 0) {
        /* Restore default SIGINT so Ctrl-C kills the child. */
        signal(SIGINT, SIG_DFL);
        /* Child: handle redirects */
        if (infile) {
            close(0);
            if (open(infile, O_RDONLY) < 0) {
                printf("sh: cannot open %s\n", infile);
                exit(1);
            }
        }
        if (outfile) {
            close(1);
            int oflags = O_WRONLY | O_CREATE;
            if (out_append) {
                int fd = open(outfile, oflags);
                if (fd < 0) { printf("sh: cannot open %s\n", outfile); exit(1); }
                lseek(fd, 0, SEEK_END);
            } else {
                if (open(outfile, oflags | O_TRUNC) < 0) {
                    printf("sh: cannot create %s\n", outfile);
                    exit(1);
                }
            }
        }

        exec(argv[0], argv);
        /* If bare name failed, try /bin/<name> */
        if (argv[0][0] != '/') {
            char path[64];
            snprintf(path, sizeof(path), "/bin/%s", argv[0]);
            exec(path, argv);
        }
        /* Distinguish "binary doesn't exist" from "exec failed
           for another reason" (typically out of memory). */
        {
            struct stat st;
            int exists = (stat(argv[0], &st) == 0);
            if (!exists && argv[0][0] != '/') {
                char p2[128];
                snprintf(p2, sizeof(p2), "/bin/%s", argv[0]);
                exists = (stat(p2, &st) == 0);
            }
            if (exists)
                printf("sh: %s: exec failed (out of memory?)\n", argv[0]);
            else
                printf("sh: %s: command not found\n", argv[0]);
        }
        exit(1);
    } else if (pid > 0) {
        if (bg) {
            int id = jobs_add(pid, line);
            printf("[%d] %d\n", id, pid);
        } else {
            /* Make the child the terminal's foreground process so
               Ctrl-C goes there, not to us. Programs like bounce
               that never read the console wouldn't otherwise be
               reachable from the keyboard at all. The shell will
               reclaim foreground on its next readraw call. */
            if (interactive) setfgpid(pid);
            settty(pid);
            wait2(&last_status);
            settty(getpid());
        }
    } else {
        printf("sh: fork failed\n");
    }
}

/* Top-level entry: strip surrounding quotes/escapes (so the
 * tokeniser doesn't trip on quoted spaces, ampersands, pipes,
 * redirections), strip the trailing background `&`, then dispatch.
 * The quote-strip pass replaces protected metacharacters with
 * sentinel bytes which parse_cmd undoes per token. */
static void
dispatch_line(char *line)
{
    quote_strip(line);
    int bg = strip_background(line);
    if (line[0] == 0)
        return;
    runcmd(line, bg);
}

int main(int argc, char **argv)
{
    (void)argc; (void)argv;
    char buf[MAXLINE];

    /* Set default environment if not already set */
    if (!getenv("PATH"))  setenv("PATH", "/bin");
    if (!getenv("HOME"))  setenv("HOME", "/");

    /* If fd 0 is the console device we get raw mode + history; for
       a socket (telnetd) or pipe, fstat fails or returns non-T_DEVICE
       and we fall back to a plain line-buffered read loop. */
    struct stat st0;
    interactive = (fstat(0, &st0) == 0 && st0.type == T_DEVICE);

    /* Ignore SIGINT so Ctrl-C doesn't kill the shell. Child
       processes get their own default handler after exec. For
       telnet, the kernel's tty_pid mechanism delivers SIGINT
       directly to the foreground child via settty(child_pid). */
    signal(SIGINT, SIG_IGN);

    /* Ensure the remote terminal shows a cursor. */
    if (!interactive)
        write(1, "\x1b[?25h", 6);

    /* Display welcome message on first start. */
    {
        int mfd = open("/etc/1st.md", O_RDONLY);
        if (mfd >= 0) {
            char mbuf[512];
            int nr;
            while ((nr = read(mfd, mbuf, sizeof(mbuf))) > 0)
                write(1, mbuf, nr);
            close(mfd);
        }
    }

    for (;;) {
        /* Reap any background jobs that finished while we were
           idle, and announce them, before drawing the next prompt. */
        jobs_reap();

        printf("$ ");
        char *line = interactive ? readline(buf, MAXLINE)
                                 : readline_cooked(buf, MAXLINE);
        if (line == NULL) {
            /* Signal-interrupted read returns NULL -- print a
               fresh prompt. Real EOF (Ctrl-D) also returns NULL;
               the shell restarts via init's loop. */
            printf("\n");
            continue;
        }
        if (buf[0] == 0)
            continue;

        hist_add(buf);

        char expanded[MAXLINE];
        expand_vars(buf, expanded, MAXLINE);
        dispatch_line(expanded);
    }
    return 0;
}
