/* Program entry: map the game, set up its Windows view (command line, its folder as cwd), run its entry point.
   (A plug-in build has its own entry: plughost.c.) */
#ifndef PE2_PLUGIN
#include "pe2.h"
#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <libgen.h>
/* A converted program opened from the Finder (its parent is launchd) has nowhere to print: its messages go to
   ~/Library/Logs/DAISY/<program>.log, newest run only, where DAISY's Send logs button collects them. Started from a
   terminal or by the converter's own checks, it prints as before. */
static void daisy_log_to_file_as(const char *argv0, int force) {
    const char *h = getenv("HOME"); if ((!force && (getppid() != 1 || isatty(2))) || !h || !argv0) return;
    char d[1024], p[1400], n[512]; snprintf(n, sizeof n, "%s", argv0); snprintf(d, sizeof d, "%s/Library/Logs", h); mkdir(d, 0755);
    snprintf(d, sizeof d, "%s/Library/Logs/DAISY", h); mkdir(d, 0755); snprintf(p, sizeof p, "%s/%s.log", d, basename(n));
    int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0644); if (fd >= 0) { dup2(fd, 2); close(fd); }
}
static void daisy_log_to_file(const char *argv0) { daisy_log_to_file_as(argv0, 0); }
/* A console program (PE subsystem 3) opened from the Finder has no terminal: nothing it writes is seen and it cannot
   read a key (Crawl's console build stopped at its first screen-buffer call). It is started again inside Terminal;
   there its messages go to the log, so they do not land on the program's screen. */
static int console_program(const char *exe_win) {
    char *h = win2host(exe_win); if (!h) return 0;
    int fd = open(h, O_RDONLY); free(h); if (fd < 0) return 0;
    uint8_t b[512]; ssize_t n = read(fd, b, sizeof b); close(fd);
    if (n < 0x40 || b[0] != 'M' || b[1] != 'Z') return 0;
    uint32_t o; memcpy(&o, b + 0x3c, 4); if (o + 24 + 70 > (uint32_t)n) return 0;
    uint16_t sub; memcpy(&sub, b + o + 24 + 68, 2); return sub == 3;
}
static void console_terminal(const char *exe_win, char **argv) {
    if (getenv("DAISY_NO_TERMINAL") || !console_program(exe_win)) return;
    if (isatty(1)) { daisy_log_to_file_as(argv[0], 1); return; }
    if (getppid() != 1) return;                 /* started by a script or a pipe: it wanted the output there */
    char self[1024]; if (!realpath(argv[0], self)) return;
    execl("/usr/bin/open", "open", "-a", "Terminal", self, (char *)0);
}
extern const char *pe2_program_exe;            /* generated */
void pe2_set_cmdline(const char *exe_win, int argc, char **argv);
void pe2_set_cwd_win(const char *w);
static void start(int argc, char **argv) {
    char exe_win[300]; snprintf(exe_win, sizeof exe_win, "%s\\%s", pe2_gamedir_win, pe2_program_exe);
    console_terminal(exe_win, argv);
    pe2_set_cmdline(exe_win, argc - 1, argv + 1);
    pe2_set_cwd_win(pe2_gamedir_win);
    pe2_run(pe2_program_exe);
}
#ifdef PE2_GUI32
/* A program with a window interface runs on a thread of its own; the Mac main thread serves its windows (Cocoa
   works on the main thread only). The main thread waits until the loader has claimed the low address ranges, so
   nothing the system maps meanwhile lands where a module goes. */
#include <pthread.h>
#include <dispatch/dispatch.h>
void w64_main_loop(void);
static int g_argc; static char **g_argv; static dispatch_semaphore_t g_ready;
static void *program(void *x) {
    (void)x; pe2_init(g_argc, g_argv); dispatch_semaphore_signal(g_ready);
    start(g_argc, g_argv); fflush(0); exit(0);
}
int main(int argc, char **argv) {
    daisy_log_to_file(argv[0]);
    g_argc = argc; g_argv = argv; g_ready = dispatch_semaphore_create(0);
    pthread_t t; pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setstacksize(&at, 64 << 20);
    if (pthread_create(&t, &at, program, 0)) { fprintf(stderr, "pe2: cannot start the program thread\n"); return 1; }
    dispatch_semaphore_wait(g_ready, DISPATCH_TIME_FOREVER);
    w64_main_loop();
    return 0;
}
#else
int main(int argc, char **argv) {
    daisy_log_to_file(argv[0]);
    pe2_init(argc, argv);
    start(argc, argv);
    return 0;
}
#endif
#endif
