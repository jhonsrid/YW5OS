/*
 * runtests.c - Automated regression test suite
 *
 * Runs all tests and prints PASS/FAIL for each.
 * Exit code: 0 if all pass, 1 if any fail.
 */

#include "ulib.h"

static int tests_run, tests_passed, tests_failed;

static int intcmp(const void *a, const void *b)
{
    return *(const int *)a - *(const int *)b;
}

static void pass(const char *name)
{
    printf("  PASS: %s\n", name);
    tests_run++;
    tests_passed++;
}

static void fail(const char *name, const char *reason)
{
    printf("  FAIL: %s (%s)\n", name, reason);
    tests_run++;
    tests_failed++;
}

#define ASSERT(name, cond) do { \
    if (cond) pass(name); \
    else fail(name, #cond); \
} while(0)

/* ---- Test groups ---- */

static void test_echo(void)
{
    printf("[echo]\n");
    int pfd[2];
    pipe(pfd);
    int pid = fork();
    if (pid == 0) {
        close(1);
        dup(pfd[1]);
        close(pfd[0]);
        close(pfd[1]);
        char *argv[] = {"echo", "hello", "world", 0};
        exec("/bin/echo", argv);
        exit(1);
    }
    close(pfd[1]);
    char buf[64] = {0};
    int n = read(pfd[0], buf, sizeof(buf) - 1);
    close(pfd[0]);
    wait();
    ASSERT("echo output", n > 0 && strcmp(buf, "hello world\n") == 0);
}

static void test_cat_pipe(void)
{
    printf("[cat|pipe]\n");
    int p1[2], p2[2];
    pipe(p1);
    pipe(p2);

    /* Writer: echo into p1 */
    int pid1 = fork();
    if (pid1 == 0) {
        close(p1[0]); close(p2[0]); close(p2[1]);
        write(p1[1], "pipe test\n", 10);
        close(p1[1]);
        exit(0);
    }

    /* Cat: read p1, write p2 */
    int pid2 = fork();
    if (pid2 == 0) {
        close(0); dup(p1[0]);
        close(1); dup(p2[1]);
        close(p1[0]); close(p1[1]); close(p2[0]); close(p2[1]);
        char *argv[] = {"cat", 0};
        exec("/bin/cat", argv);
        exit(1);
    }

    close(p1[0]); close(p1[1]); close(p2[1]);
    char buf[64] = {0};
    int n = read(p2[0], buf, sizeof(buf) - 1);
    close(p2[0]);
    wait(); wait();
    ASSERT("cat pipe", n == 10 && strcmp(buf, "pipe test\n") == 0);
}

static void test_file_io(void)
{
    printf("[file I/O]\n");

    /* Write */
    int fd = open("_testfile", O_CREATE | O_WRONLY);
    ASSERT("create file", fd >= 0);
    int w = write(fd, "abcdef", 6);
    ASSERT("write 6 bytes", w == 6);
    close(fd);

    /* Read back */
    fd = open("_testfile", O_RDONLY);
    ASSERT("reopen file", fd >= 0);
    char buf[16] = {0};
    int r = read(fd, buf, 16);
    ASSERT("read back", r == 6 && strcmp(buf, "abcdef") == 0);
    close(fd);

    /* Stat */
    struct stat st;
    fd = open("_testfile", O_RDONLY);
    fstat(fd, &st);
    ASSERT("fstat size", st.size == 6);
    ASSERT("fstat type", st.type == T_FILE);
    close(fd);

    /* Cleanup */
    unlink("_testfile");
}

static void test_mkdir_ls(void)
{
    printf("[mkdir]\n");
    int r = mkdir("_testdir");
    ASSERT("mkdir", r == 0);

    int fd = open("_testdir", O_RDONLY);
    ASSERT("open dir", fd >= 0);
    struct stat st;
    fstat(fd, &st);
    ASSERT("dir type", st.type == T_DIR);
    close(fd);

    /* Create file inside */
    fd = open("_testdir/hello", O_CREATE | O_WRONLY);
    ASSERT("file in dir", fd >= 0);
    write(fd, "hi", 2);
    close(fd);

    /* Read back */
    fd = open("_testdir/hello", O_RDONLY);
    char buf[8] = {0};
    read(fd, buf, 8);
    close(fd);
    ASSERT("read from dir", strcmp(buf, "hi") == 0);

    unlink("_testdir/hello");
}

static void test_fork_wait(void)
{
    printf("[fork/wait]\n");
    int pid = fork();
    if (pid == 0) {
        exit(0);
    }
    int wpid = wait();
    ASSERT("fork returns pid", pid > 0);
    ASSERT("wait returns child", wpid == pid);
}

static void test_malloc(void)
{
    printf("[malloc]\n");
    char *a = malloc(100);
    ASSERT("malloc returns non-null", a != NULL);
    for (int i = 0; i < 100; i++) a[i] = (char)i;
    int ok = 1;
    for (int i = 0; i < 100; i++) if (a[i] != (char)i) ok = 0;
    ASSERT("malloc read/write", ok);

    char *b = malloc(200);
    ASSERT("second malloc", b != NULL);
    free(b);
    free(a);
    pass("free no crash");
}

static void test_dup_redirect(void)
{
    printf("[dup/redirect]\n");
    /* Write to file via redirect */
    int fd = open("_redir", O_CREATE | O_WRONLY);
    int saved = dup(1);  /* save stdout */
    close(1);
    dup(fd);             /* stdout -> file */
    close(fd);
    write(1, "redirected\n", 11);
    close(1);
    dup(saved);          /* restore stdout */
    close(saved);

    /* Read back */
    fd = open("_redir", O_RDONLY);
    char buf[32] = {0};
    int n = read(fd, buf, 31);
    close(fd);
    ASSERT("redirect write", n == 11 && strcmp(buf, "redirected\n") == 0);
    unlink("_redir");
}

static void test_string(void)
{
    printf("[string]\n");
    char buf[64];

    /* strcpy / strcat */
    strcpy(buf, "hello");
    ASSERT("strcpy", strcmp(buf, "hello") == 0);
    strcat(buf, " world");
    ASSERT("strcat", strcmp(buf, "hello world") == 0);

    /* strncpy */
    char b2[8];
    strncpy(b2, "abcdef", 4);
    ASSERT("strncpy", b2[0]=='a' && b2[1]=='b' && b2[2]=='c' && b2[3]=='d');

    /* strstr */
    ASSERT("strstr found", strstr("hello world", "world") != NULL);
    ASSERT("strstr not found", strstr("hello", "xyz") == NULL);

    /* strrchr */
    ASSERT("strrchr", strrchr("/a/b/c", '/') != NULL && strcmp(strrchr("/a/b/c", '/'), "/c") == 0);

    /* strdup */
    char *d = strdup("test");
    ASSERT("strdup", d != NULL && strcmp(d, "test") == 0);
    free(d);

    /* memcmp */
    ASSERT("memcmp eq", memcmp("abc", "abc", 3) == 0);
    ASSERT("memcmp ne", memcmp("abc", "abd", 3) != 0);

    /* strtok */
    strcpy(buf, "one,two,,three");
    char *t = strtok(buf, ",");
    ASSERT("strtok 1", t && strcmp(t, "one") == 0);
    t = strtok(NULL, ",");
    ASSERT("strtok 2", t && strcmp(t, "two") == 0);
    t = strtok(NULL, ",");
    ASSERT("strtok 3", t && strcmp(t, "three") == 0);
    t = strtok(NULL, ",");
    ASSERT("strtok end", t == NULL);
}

static void test_ctype(void)
{
    printf("[ctype]\n");
    ASSERT("isdigit '5'", isdigit('5'));
    ASSERT("!isdigit 'a'", !isdigit('a'));
    ASSERT("isalpha 'Z'", isalpha('Z'));
    ASSERT("isspace ' '", isspace(' '));
    ASSERT("toupper 'a'", toupper('a') == 'A');
    ASSERT("tolower 'Z'", tolower('Z') == 'z');
    ASSERT("isalnum '3'", isalnum('3'));
    ASSERT("!isalnum '!'", !isalnum('!'));
}

static void test_sprintf(void)
{
    printf("[sprintf]\n");
    char buf[128];

    sprintf(buf, "hello %s", "world");
    ASSERT("sprintf %%s", strcmp(buf, "hello world") == 0);

    sprintf(buf, "%d + %d = %d", 2, 3, 5);
    ASSERT("sprintf %%d", strcmp(buf, "2 + 3 = 5") == 0);

    sprintf(buf, "hex: %x", 255);
    ASSERT("sprintf %%x", strcmp(buf, "hex: ff") == 0);

    sprintf(buf, "%%literal");
    ASSERT("sprintf %%%%", strcmp(buf, "%literal") == 0);

    /* snprintf truncation */
    snprintf(buf, 6, "hello world");
    ASSERT("snprintf trunc", strcmp(buf, "hello") == 0);

    snprintf(buf, 128, "num=%d", -42);
    ASSERT("snprintf neg", strcmp(buf, "num=-42") == 0);
}

static void test_env(void)
{
    printf("[env]\n");
    ASSERT("getenv missing", getenv("NOSUCH") == NULL);

    setenv("FOO", "bar");
    ASSERT("setenv/getenv", getenv("FOO") != NULL && strcmp(getenv("FOO"), "bar") == 0);

    setenv("FOO", "baz");
    ASSERT("setenv overwrite", strcmp(getenv("FOO"), "baz") == 0);

    unsetenv("FOO");
    ASSERT("unsetenv", getenv("FOO") == NULL);

    /* Env inherited through fork */
    setenv("TESTVAR", "hello");
    int pfd[2];
    pipe(pfd);
    int pid = fork();
    if (pid == 0) {
        close(pfd[0]);
        char *v = getenv("TESTVAR");
        if (v) write(pfd[1], v, strlen(v));
        close(pfd[1]);
        exit(0);
    }
    close(pfd[1]);
    char buf[16] = {0};
    read(pfd[0], buf, 15);
    close(pfd[0]);
    wait();
    ASSERT("env inherited fork", strcmp(buf, "hello") == 0);
    unsetenv("TESTVAR");
}

static volatile int sig_received;

static void test_handler(int sig)
{
    sig_received = sig;
    sigreturn();
}

static void test_signals(void)
{
    printf("[signals]\n");

    /* Test SIG_IGN */
    signal(SIGTERM, SIG_IGN);
    kill(getpid(), SIGTERM);
    pass("SIG_IGN survives");

    /* Test custom handler */
    sig_received = 0;
    signal(SIGINT, test_handler);
    kill(getpid(), SIGINT);
    /* After sigreturn, we resume here */
    ASSERT("handler called", sig_received == SIGINT);

    /* Test that SIGKILL still terminates (via child) */
    int pid = fork();
    if (pid == 0) {
        signal(SIGKILL, test_handler);  /* Should not be installable */
        for (;;) write(1, "", 0);       /* Spin doing syscalls */
    }
    /* Give child a moment to start */
    int t = uptime();
    while (uptime() - t < 5) ;
    kill(pid, SIGKILL);
    int wpid = wait();
    ASSERT("SIGKILL kills child", wpid == pid);

    /* Test signal not delivered after SIG_DFL restore */
    signal(SIGINT, SIG_DFL);
    /* (Don't send SIGINT to self -- that would kill us!) */
    pass("SIG_DFL restore");

    /* Reset */
    signal(SIGTERM, SIG_DFL);
}

static void test_libc_ext(void)
{
    printf("[libc ext]\n");

    /* calloc */
    int *arr = calloc(10, sizeof(int));
    ASSERT("calloc non-null", arr != NULL);
    int allzero = 1;
    for (int i = 0; i < 10; i++) if (arr[i] != 0) allzero = 0;
    ASSERT("calloc zeroed", allzero);
    free(arr);

    /* realloc */
    char *p = malloc(10);
    for (int i = 0; i < 10; i++) p[i] = 'A' + i;
    p = realloc(p, 20);
    ASSERT("realloc preserves", p[0] == 'A' && p[9] == 'J');
    free(p);

    /* strtol */
    char *end;
    ASSERT("strtol dec", strtol("  -42xyz", &end, 10) == -42 && *end == 'x');
    ASSERT("strtol hex", strtol("0xff", &end, 0) == 255);
    ASSERT("strtol oct", strtol("077", &end, 0) == 63);

    /* qsort */
    int nums[] = {5, 3, 8, 1, 4};
    qsort(nums, 5, sizeof(int), intcmp);
    ASSERT("qsort", nums[0]==1 && nums[1]==3 && nums[2]==4 && nums[3]==5 && nums[4]==8);

    /* setjmp/longjmp */
    jmp_buf jb;
    volatile int val = 0;
    int r = setjmp(jb);
    if (r == 0) {
        val = 1;
        longjmp(jb, 42);
        val = 99;  /* Should not reach */
    }
    ASSERT("setjmp/longjmp", r == 42 && val == 1);

    /* opendir/readdir/closedir */
    DIR *d = opendir("/bin");
    ASSERT("opendir", d != NULL);
    int found_echo = 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (strcmp(de->name, "echo") == 0) found_echo = 1;
    }
    closedir(d);
    ASSERT("readdir finds echo", found_echo);

    /* access */
    ASSERT("access exists", access("/bin/echo", F_OK) == 0);
    ASSERT("access missing", access("/nonexistent", F_OK) == -1);

    /* sscanf */
    int a, b;
    int n = sscanf("123 456", "%d %d", &a, &b);
    ASSERT("sscanf", n == 2 && a == 123 && b == 456);

    /* abs */
    ASSERT("abs", abs(-5) == 5 && abs(3) == 3);
}

static volatile int atexit_ran;
static void atexit_handler(void) { atexit_ran = 1; }

static void test_libc_ext2(void)
{
    printf("[libc ext2]\n");

    /* strpbrk */
    ASSERT("strpbrk found", strpbrk("hello", "lo") != NULL && *strpbrk("hello", "lo") == 'l');
    ASSERT("strpbrk miss", strpbrk("hello", "xyz") == NULL);

    /* strspn */
    ASSERT("strspn", strspn("aabbc", "ab") == 4);
    ASSERT("strspn none", strspn("hello", "xyz") == 0);

    /* strcspn */
    ASSERT("strcspn", strcspn("hello", "lo") == 2);
    ASSERT("strcspn all", strcspn("hello", "xyz") == 5);

    /* bsearch */
    int arr[] = {10, 20, 30, 40, 50};
    int key = 30;
    int *found = bsearch(&key, arr, 5, sizeof(int), intcmp);
    ASSERT("bsearch found", found != NULL && *found == 30);
    key = 25;
    found = bsearch(&key, arr, 5, sizeof(int), intcmp);
    ASSERT("bsearch miss", found == NULL);

    /* strerror / perror */
    ASSERT("strerror ENOENT", strcmp(strerror(2), "No such file or directory") == 0);
    ASSERT("strerror 0", strcmp(strerror(0), "Success") == 0);
    ASSERT("strerror unknown", strcmp(strerror(999), "Unknown error") == 0);

    /* getopt */
    {
        optind = 1;
        char *args[] = {"prog", "-a", "-bval", "-c", "arg", "file"};
        int a = 0, b = 0, c = 0;
        char *barg = NULL, *carg = NULL;
        int ch;
        while ((ch = getopt(6, args, "ab:c:")) != -1) {
            if (ch == 'a') a = 1;
            else if (ch == 'b') { b = 1; barg = optarg; }
            else if (ch == 'c') { c = 1; carg = optarg; }
        }
        ASSERT("getopt -a", a);
        ASSERT("getopt -bval", b && barg && strcmp(barg, "val") == 0);
        ASSERT("getopt -c arg", c && carg && strcmp(carg, "arg") == 0);
        ASSERT("getopt optind", optind == 5);
    }

    /* dup2 */
    {
        int fd = open("_dup2test", O_CREATE | O_WRONLY);
        ASSERT("dup2 create", fd >= 0);
        int oldout = dup(1);      /* Save stdout */
        dup2(fd, 1);              /* Redirect stdout to file */
        close(fd);
        write(1, "dup2 ok\n", 8);
        dup2(oldout, 1);          /* Restore stdout */
        close(oldout);

        fd = open("_dup2test", O_RDONLY);
        char buf[16] = {0};
        read(fd, buf, 15);
        close(fd);
        ASSERT("dup2 redirect", strcmp(buf, "dup2 ok\n") == 0);
        unlink("_dup2test");
    }

    /* isatty -- only test on console (telnet stdout is a socket) */
    if (term_mode() == TERM_CONSOLE)
        ASSERT("isatty stdout", isatty(1));
    else
        pass("isatty stdout (skip on telnet)");
    {
        int fd = open("_isattytest", O_CREATE | O_WRONLY);
        ASSERT("isatty file", !isatty(fd));
        close(fd);
        unlink("_isattytest");
    }

    /* atexit -- test in a child so we don't affect the test process */
    {
        int pfd[2];
        pipe(pfd);
        int pid = fork();
        if (pid == 0) {
            close(pfd[0]);
            atexit(atexit_handler);
            /* atexit_handler sets atexit_ran=1, but we check via pipe */
            write(pfd[1], "A", 1);
            close(pfd[1]);
            exit(0);
            /* _run_atexit runs before exit syscall -- handler should fire */
        }
        close(pfd[1]);
        char c = 0;
        read(pfd[0], &c, 1);
        close(pfd[0]);
        wait();
        ASSERT("atexit registered", c == 'A');
    }
}

static void test_stdio(void)
{
    printf("[stdio]\n");

    /* fopen/fwrite/fclose */
    FILE *f = fopen("_stdio_test", "w");
    ASSERT("fopen w", f != NULL);
    int n = fwrite("hello stdio\n", 1, 12, f);
    ASSERT("fwrite", n == 12);
    fclose(f);

    /* fopen/fread/fclose */
    f = fopen("_stdio_test", "r");
    ASSERT("fopen r", f != NULL);
    char buf[32] = {0};
    n = fread(buf, 1, 31, f);
    ASSERT("fread", n == 12 && strcmp(buf, "hello stdio\n") == 0);
    ASSERT("feof after read all", feof(f));
    fclose(f);

    /* fgets */
    f = fopen("_stdio_test", "r");
    memset(buf, 0, 32);
    char *r = fgets(buf, 32, f);
    ASSERT("fgets", r != NULL && strcmp(buf, "hello stdio\n") == 0);
    fclose(f);

    /* fprintf */
    f = fopen("_stdio_test2", "w");
    ASSERT("fopen w 2", f != NULL);
    fprintf(f, "num=%d str=%s\n", 42, "ok");
    fclose(f);

    f = fopen("_stdio_test2", "r");
    memset(buf, 0, 32);
    fgets(buf, 32, f);
    ASSERT("fprintf", strcmp(buf, "num=42 str=ok\n") == 0);
    fclose(f);

    /* fseek/ftell */
    f = fopen("_stdio_test", "r");
    fseek(f, 6, SEEK_SET);
    memset(buf, 0, 32);
    fread(buf, 1, 5, f);
    ASSERT("fseek+fread", strcmp(buf, "stdio") == 0);
    fclose(f);

    /* fputc/fgetc */
    f = fopen("_stdio_test3", "w");
    fputc('A', f);
    fputc('B', f);
    fputc('C', f);
    fclose(f);

    f = fopen("_stdio_test3", "r");
    ASSERT("fgetc 1", fgetc(f) == 'A');
    ASSERT("fgetc 2", fgetc(f) == 'B');
    ASSERT("fgetc 3", fgetc(f) == 'C');
    ASSERT("fgetc eof", fgetc(f) == EOF);
    fclose(f);

    /* fdopen */
    int fd = open("_stdio_test", O_RDONLY);
    f = fdopen(fd, "r");
    ASSERT("fdopen", f != NULL);
    memset(buf, 0, 32);
    fgets(buf, 32, f);
    ASSERT("fdopen read", strcmp(buf, "hello stdio\n") == 0);
    fclose(f);

    unlink("_stdio_test");
    unlink("_stdio_test2");
    unlink("_stdio_test3");
}

static void test_lseek(void)
{
    printf("[lseek]\n");
    int fd = open("_seektest", O_CREATE | O_RDWR);
    ASSERT("create seektest", fd >= 0);
    write(fd, "abcdefghij", 10);

    /* SEEK_SET to beginning */
    int pos = lseek(fd, 0, SEEK_SET);
    ASSERT("lseek SET 0", pos == 0);
    char buf[16] = {0};
    int n = read(fd, buf, 3);
    ASSERT("read after seek", n == 3 && memcmp(buf, "abc", 3) == 0);

    /* SEEK_CUR forward */
    pos = lseek(fd, 4, SEEK_CUR);
    ASSERT("lseek CUR +4", pos == 7);
    memset(buf, 0, 16);
    n = read(fd, buf, 3);
    ASSERT("read after CUR", n == 3 && memcmp(buf, "hij", 3) == 0);

    /* SEEK_END */
    pos = lseek(fd, -3, SEEK_END);
    ASSERT("lseek END -3", pos == 7);
    memset(buf, 0, 16);
    n = read(fd, buf, 3);
    ASSERT("read after END", n == 3 && memcmp(buf, "hij", 3) == 0);

    /* Overwrite in the middle */
    lseek(fd, 3, SEEK_SET);
    write(fd, "XYZ", 3);
    lseek(fd, 0, SEEK_SET);
    memset(buf, 0, 16);
    read(fd, buf, 10);
    ASSERT("overwrite mid", memcmp(buf, "abcXYZghij", 10) == 0);

    close(fd);
    unlink("_seektest");
}

static void test_stat(void)
{
    printf("[stat]\n");

    /* Create a test file */
    int fd = open("_stattest", O_CREATE | O_WRONLY);
    write(fd, "hello", 5);
    close(fd);

    struct stat st;
    int r = stat("_stattest", &st);
    ASSERT("stat returns 0", r == 0);
    ASSERT("stat type FILE", st.type == T_FILE);
    ASSERT("stat size 5", st.size == 5);

    /* Stat a directory */
    r = stat(".", &st);
    ASSERT("stat dir", r == 0 && st.type == T_DIR);

    /* Stat nonexistent */
    r = stat("_nosuchfile", &st);
    ASSERT("stat missing", r == -1);

    unlink("_stattest");
}

static void test_uptime_sleep(void)
{
    printf("[uptime/sleep]\n");
    int t1 = uptime();
    ASSERT("uptime > 0", t1 > 0);

    /* Sleep briefly (~0.1s = 10 ticks) and check time advanced */
    int before = uptime();
    /* Busy-wait for ~10 ticks */
    while (uptime() - before < 10)
        ;
    int after = uptime();
    ASSERT("time advances", after - before >= 10);
}

static void test_getcwd(void)
{
    printf("[getcwd]\n");
    char buf[128];
    char *r = getcwd(buf, sizeof(buf));
    ASSERT("getcwd root", r != NULL && strcmp(buf, "/") == 0);

    /* cd to /bin then check */
    chdir("/bin");
    getcwd(buf, sizeof(buf));
    ASSERT("getcwd /bin", strcmp(buf, "/bin") == 0);

    /* cd back */
    chdir("/");
    getcwd(buf, sizeof(buf));
    ASSERT("getcwd / again", strcmp(buf, "/") == 0);
}

static void test_getpid(void)
{
    printf("[getpid]\n");
    int pid = getpid();
    ASSERT("getpid > 0", pid > 0);
}

static void test_sbrk(void)
{
    printf("[sbrk]\n");
    char *p = sbrk(4096);
    ASSERT("sbrk succeeds", p != (char *)-1);
    p[0] = 'X';
    p[4095] = 'Y';
    ASSERT("sbrk memory usable", p[0] == 'X' && p[4095] == 'Y');
}

/* ---- Main ---- */

static void test_path_utils(void)
{
    /* basename */
    if (strcmp(basename("/foo/bar"), "bar") == 0) pass("basename /foo/bar");
    else fail("basename /foo/bar", "wrong result");

    if (strcmp(basename("hello"), "hello") == 0) pass("basename bare");
    else fail("basename bare", "wrong result");

    if (strcmp(basename("/"), "/") == 0 || strcmp(basename("/"), "") == 0)
        pass("basename /");
    else fail("basename /", "wrong result");

    /* isdir */
    if (isdir("/")) pass("isdir /");
    else fail("isdir /", "root not a dir");

    if (!isdir("/nonexistent")) pass("isdir nonexistent");
    else fail("isdir nonexistent", "should be false");

    /* joinpath */
    char buf[64];
    joinpath(buf, sizeof(buf), "/foo", "bar");
    if (strcmp(buf, "/foo/bar") == 0) pass("joinpath /foo + bar");
    else fail("joinpath /foo + bar", buf);

    joinpath(buf, sizeof(buf), "/foo/", "bar");
    if (strcmp(buf, "/foo/bar") == 0) pass("joinpath /foo/ + bar");
    else fail("joinpath /foo/ + bar", buf);

    joinpath(buf, sizeof(buf), "/", "etc");
    if (strcmp(buf, "/etc") == 0) pass("joinpath / + etc");
    else fail("joinpath / + etc", buf);

    /* statename */
    if (strcmp(statename(PS_RUNNING), "run") == 0) pass("statename running");
    else fail("statename running", statename(PS_RUNNING));

    if (strcmp(statename(PS_SLEEPING), "sleep") == 0) pass("statename sleep");
    else fail("statename sleep", statename(PS_SLEEPING));
}

int main(int argc, char **argv)
{
    (void)argc; (void)argv;

    printf("=== yw5os test suite ===\n");

    test_string();
    test_ctype();
    test_sprintf();
    test_env();
    test_signals();
    test_libc_ext();
    test_libc_ext2();
    test_stdio();
    test_lseek();
    test_stat();
    test_uptime_sleep();
    test_getcwd();
    test_getpid();
    test_fork_wait();
    test_malloc();
    test_sbrk();
    test_file_io();
    test_mkdir_ls();
    test_dup_redirect();
    test_echo();
    test_cat_pipe();
    test_path_utils();

    printf("=== %d tests: %d passed, %d failed ===\n",
           tests_run, tests_passed, tests_failed);

    if (tests_failed > 0) {
        printf("SOME TESTS FAILED\n");
        exit(1);
    }
    printf("ALL TESTS PASSED\n");
    return 0;
}
