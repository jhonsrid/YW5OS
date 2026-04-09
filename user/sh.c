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

#define MAXARGS 10
#define MAXLINE 256
#define HISTSIZE 32
#define MAXJOBS  8

static int last_status;  /* Exit status of last command ($?) */

/* ---- Background-job table ---- *
 *
 * Each entry tracks one shell-launched background pipeline. We don't
 * have process groups, so a "job" here is a single pid (the head of
 * the pipeline) — pipelines run in background as a unit because the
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

/*
 * readline - Read a line with history support using readraw().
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
        int c = readraw();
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
                pos--;
                write(1, "\b \b", 3);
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

        if (c == 27) {  /* ESC — start of arrow key sequence */
            int c2 = readraw();
            if (c2 != '[') continue;
            int c3 = readraw();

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

            /* Ignore other escape sequences (Left, Right, etc.) */
            continue;
        }

        /* Regular printable character */
        if (c >= 32 && c < 127 && pos < max - 1) {
            buf[pos++] = c;
            char ch = c;
            write(1, &ch, 1);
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
        } else if (*s == '<') {
            s = skip_ws(s + 1);
            *infile = s;
            s = skip_token(s);
            if (*s) *s++ = 0;
        } else {
            if (*argc < MAXARGS) {
                argv[*argc] = s;
                (*argc)++;
            }
            s = skip_token(s);
            if (*s) *s++ = 0;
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

    /* No pipe — simple command */
    parse_cmd(line, argv, &argc, &infile, &outfile);

    if (argc == 0)
        return;

    /* Builtins */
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
        setfgpid(pid);
        /* Block until the foregrounded job exits, then drop it from
           the table. waitpid loops on wait2 internally so it'll skip
           past any *other* zombies that show up first. */
        waitpid(pid, &last_status, 0);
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
        printf("sh: %s: command not found\n", argv[0]);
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
            setfgpid(pid);
            wait2(&last_status);
        }
    } else {
        printf("sh: fork failed\n");
    }
}

/* Top-level entry: strip trailing `&`, then dispatch. */
static void
dispatch_line(char *line)
{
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

    for (;;) {
        /* Reap any background jobs that finished while we were
           idle, and announce them, before drawing the next prompt. */
        jobs_reap();

        printf("$ ");
        if (readline(buf, MAXLINE) == NULL)
            break;
        if (buf[0] == 0)
            continue;

        hist_add(buf);

        char expanded[MAXLINE];
        expand_vars(buf, expanded, MAXLINE);
        dispatch_line(expanded);
    }
    return 0;
}
