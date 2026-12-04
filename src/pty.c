/*
 * portty — POSIX pseudo-terminal (PTY) management
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thomas Christensen
 */

#define _GNU_SOURCE
#include "common.h"
#include "portty_pty.h"
#include <errno.h>
#include <fcntl.h>
#if defined(__APPLE__)
#include <util.h>
#else
#include <pty.h>
#endif
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

struct PtyContext
{
    int master_fd;
    pid_t child_pid;
    int rows;
    int cols;
    int win_w_px; /* grid size in DEVICE pixels (0 = unreported) */
    int win_h_px;
    int exit_status;              /* valid once exited is true */
    bool exited;                  /* sticky: child reaped (by anyone) */
    pthread_mutex_t exit_lock;    /* guards exit_status/exited/child_pid */
    struct termios saved_termios; /* line discipline as portty set it up */
    bool have_saved_termios;
};

// Self-pipe for SIGCHLD notification
static int sigchld_pipe[2] = { -1, -1 };
static struct sigaction old_sigchld_action;
static bool sigchld_handler_installed = false;

// SIGCHLD handler - writes to pipe (async-signal-safe)
static void sigchld_handler(int sig)
{
    (void)sig;
    // write() is async-signal-safe
    char c = 1;
    int saved_errno = errno;
    ssize_t r = write(sigchld_pipe[1], &c, 1);
    (void)r;
    errno = saved_errno;
}

int pty_signal_init(void)
{
    // Create self-pipe
    if (pipe(sigchld_pipe) < 0) {
        fprintf(stderr, "ERROR: pipe() failed: %s\n", strerror(errno));
        return -1;
    }

    // Set both ends to non-blocking
    int flags = fcntl(sigchld_pipe[0], F_GETFL);
    if (flags >= 0)
        fcntl(sigchld_pipe[0], F_SETFL, flags | O_NONBLOCK);

    flags = fcntl(sigchld_pipe[1], F_GETFL);
    if (flags >= 0)
        fcntl(sigchld_pipe[1], F_SETFL, flags | O_NONBLOCK);

    // Set close-on-exec to avoid leaking to child
    fcntl(sigchld_pipe[0], F_SETFD, FD_CLOEXEC);
    fcntl(sigchld_pipe[1], F_SETFD, FD_CLOEXEC);

    // Install SIGCHLD handler
    struct sigaction sa;
    sa.sa_handler = sigchld_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART | SA_NOCLDSTOP;

    if (sigaction(SIGCHLD, &sa, &old_sigchld_action) < 0) {
        fprintf(stderr, "ERROR: sigaction() failed: %s\n", strerror(errno));
        close(sigchld_pipe[0]);
        close(sigchld_pipe[1]);
        sigchld_pipe[0] = sigchld_pipe[1] = -1;
        return -1;
    }

    sigchld_handler_installed = true;
    vlog("SIGCHLD handler installed, signal pipe fd=%d\n", sigchld_pipe[0]);
    return 0;
}

void pty_signal_cleanup(void)
{
    // Restore old signal handler
    if (sigchld_handler_installed) {
        sigaction(SIGCHLD, &old_sigchld_action, NULL);
        sigchld_handler_installed = false;
    }

    // Close pipe
    if (sigchld_pipe[0] >= 0) {
        close(sigchld_pipe[0]);
        sigchld_pipe[0] = -1;
    }
    if (sigchld_pipe[1] >= 0) {
        close(sigchld_pipe[1]);
        sigchld_pipe[1] = -1;
    }

    vlog("SIGCHLD handler cleaned up\n");
}

int pty_signal_get_fd(void)
{
    return sigchld_pipe[0];
}

void pty_signal_drain(PtyContext *ctx)
{
    if (sigchld_pipe[0] < 0)
        return;

    // Drain all bytes from the pipe
    char buf[64];
    while (read(sigchld_pipe[0], buf, sizeof(buf)) > 0) {
        // Keep draining
    }

    if (!ctx)
        return;

    /* Reap every child that has exited. The PTY's own child carries a status
     * the rest of the app reads (pty_poll_exit, the debug script's
     * await-exit/assert-exit), so record it on the context. The short-lived
     * helpers os_compat forks for open_url/spawn_process are nobody's to
     * wait for — without this they stay zombies for the life of the process,
     * one per link opened or new window spawned.
     *
     * The exit lock serialises the reaping with pty_poll_exit/pty_is_running
     * on the event-loop thread: waitpid is not safe to race on one pid, and
     * the loser would see ECHILD instead of the sticky status. */
    pthread_mutex_lock(&ctx->exit_lock);
    for (;;) {
        int status = 0;
        pid_t pid = waitpid(-1, &status, WNOHANG);
        if (pid <= 0)
            break;
        if (pid != ctx->child_pid)
            continue;

        vlog("PTY child exited: pid=%d, status=%d\n", pid, status);
        ctx->exit_status =
            WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
        ctx->exited = true;
        ctx->child_pid = -1;
    }
    pthread_mutex_unlock(&ctx->exit_lock);
}

/* winsize pixel fields are unsigned short. */
static unsigned short ws_px(int px)
{
    if (px < 0)
        return 0;
    if (px > 65535)
        return 65535;
    return (unsigned short)px;
}

/* Push a grid size and the grid's pixel extent to the child. */
static int pty_push_winsize(PtyContext *ctx, int rows, int cols)
{
    struct winsize ws = {
        .ws_row = (unsigned short)rows,
        .ws_col = (unsigned short)cols,
        .ws_xpixel = ws_px(ctx->win_w_px),
        .ws_ypixel = ws_px(ctx->win_h_px)
    };

    if (ioctl(ctx->master_fd, TIOCSWINSZ, &ws) < 0) {
        fprintf(stderr, "ERROR: ioctl TIOCSWINSZ failed: %s\n", strerror(errno));
        return -1;
    }
    return 0;
}

PtyContext *pty_create(int rows, int cols, int grid_w_px, int grid_h_px,
                       char *const argv[])
{
    PtyContext *ctx = calloc(1, sizeof(PtyContext));
    if (!ctx) {
        fprintf(stderr, "ERROR: Failed to allocate PTY context\n");
        return NULL;
    }

    ctx->rows = rows;
    ctx->cols = cols;
    ctx->win_w_px = grid_w_px > 0 ? grid_w_px : 0;
    ctx->win_h_px = grid_h_px > 0 ? grid_h_px : 0;
    ctx->master_fd = -1;
    ctx->child_pid = -1;
    if (pthread_mutex_init(&ctx->exit_lock, NULL) != 0) {
        fprintf(stderr, "ERROR: Failed to initialize PTY exit lock\n");
        free(ctx);
        return NULL;
    }

    // Set up initial window size — the child sees the grid's pixel
    // extent from its first TIOCGWINSZ, so an image viewer started as
    // `portty -- chafa picture.png` sizes its output correctly.
    struct winsize ws = {
        .ws_row = (unsigned short)rows,
        .ws_col = (unsigned short)cols,
        .ws_xpixel = ws_px(ctx->win_w_px),
        .ws_ypixel = ws_px(ctx->win_h_px)
    };

    // Create PTY and fork
    pid_t pid = forkpty(&ctx->master_fd, NULL, NULL, &ws);
    if (pid < 0) {
        fprintf(stderr, "ERROR: forkpty failed: %s\n", strerror(errno));
        pthread_mutex_destroy(&ctx->exit_lock);
        free(ctx);
        return NULL;
    }

    /* Snapshot the slave's line-discipline settings so the terminal
     * reset can restore them: a program that puts the terminal in raw
     * mode and dies without restoring it leaves the shell without echo
     * and without line editing. VERASE is forced to DEL here to match
     * what the child sets up after exec, so the snapshot is what the
     * child actually ends up with. */
    if (tcgetattr(ctx->master_fd, &ctx->saved_termios) == 0) {
        ctx->saved_termios.c_cc[VERASE] = 0x7f;
        ctx->have_saved_termios = true;
    }

    if (pid == 0) {
        // Child process - exec command or default shell

        // A terminal child starts with default SIGPIPE/SIGXFSZ, not the
        // terminal's own dispositions: the pair arrives ignored (the
        // service manager ignores SIGPIPE, SDL3 ignores SIGXFSZ at
        // init), and SIG_IGN survives execve. Bash restores the
        // inherited ignore in every command it execs
        // (reset_terminating_signals), so without this reset a shell
        // pipeline like `grep | head` reports write errors where dying
        // quietly is the convention. Caught handlers do not survive
        // execve; only the ignored pair needs the reset.
        signal(SIGPIPE, SIG_DFL);
        signal(SIGXFSZ, SIG_DFL);

        // Ensure erase character is DEL (0x7F) to match terminfo kbs=^?
        // macOS defaults to ^H which causes visual backspace issues
        struct termios tios;
        if (tcgetattr(STDIN_FILENO, &tios) == 0) {
            tios.c_cc[VERASE] = 0x7f;
            tcsetattr(STDIN_FILENO, TCSANOW, &tios);
        }

        // Set TERM environment variable.
        // The portty entry is a single terminfo definition with
        // three aliases (portty-vty-256color, portty-256color,
        // portty). It inherits xterm-256color and adds the Tc flag
        // plus extension caps (Smulx, Setulc, Ss/Se, Ms, BE/BD, PS/PE).
        // Tc carries the truecolor signal: apps that respect it emit
        // \e[38;2;R;G;Bm directly. We default to the vty-named alias so
        // Haskell vty-unix TUIs (brick, matterhorn) see clean
        // xterm-256color inheritance. COLORTERM=truecolor below covers
        // apps that ignore terminfo and check the env var.
        setenv("TERM", "portty-vty-256color", 1);

        // Declare the cell-width contract to child processes (see
        // common.h). TERM already names the terminal, but a capability
        // marker lets a TUI follow an engine change without maintaining
        // a terminal-name list: PORTTY is identity, PORTTY_WIDTH is the
        // contract. TERM_PROGRAM=ghostty below is unrelated — it exists
        // so third-party keyboard-protocol allowlists opt in.
        setenv("PORTTY", "1", 1);
        setenv("PORTTY_WIDTH", PORTTY_WIDTH_CONTRACT, 1);

        // Point to our installed terminfo database
#ifdef PORTTY_DATADIR
        {
            char buf[4096];
            const char *home = getenv("HOME");
            const char *existing = getenv("TERMINFO_DIRS");
            if (existing) {
                snprintf(buf, sizeof(buf),
                         PORTTY_DATADIR "/terminfo:%s/.terminfo:%s",
                         home ? home : "", existing);
            } else {
                snprintf(buf, sizeof(buf),
                         PORTTY_DATADIR "/terminfo:%s/.terminfo:",
                         home ? home : "");
            }
            setenv("TERMINFO_DIRS", buf, 1);
        }
#endif

        // Help emacs find our term/*.el file
#ifdef PORTTY_DATADIR
        {
            char buf[4096];
            const char *existing = getenv("EMACSLOADPATH");
            if (existing) {
                snprintf(buf, sizeof(buf),
                         PORTTY_DATADIR "/emacs/site-lisp:%s", existing);
            } else {
                snprintf(buf, sizeof(buf),
                         PORTTY_DATADIR "/emacs/site-lisp:");
            }
            setenv("EMACSLOADPATH", buf, 1);
        }
#endif

        // Also set COLORTERM for applications that check it
        setenv("COLORTERM", "truecolor", 1);

        // Advertise kitty keyboard protocol support to TUIs that
        // gate progressive enhancement on TERM_PROGRAM rather than
        // probing via XTVERSION. Helix and Neovim all
        // allowlist a small set of TERM_PROGRAM values; portty
        // isn't in that list, so we identify as `ghostty` — the
        // architecturally closest peer (in-process VT engine, no
        // libvterm) — to opt into the kitty kb push that Shift+Enter,
        // Ctrl+Tab and friends rely on. terminfo lookup is unaffected
        // because that uses TERM, not TERM_PROGRAM.
        setenv("TERM_PROGRAM", "ghostty", 1);

        // Set window title via PROMPT_COMMAND for bash.
        // Fedora's /etc/bashrc guards its PROMPT_COMMAND setup with
        // [ -z "$PROMPT_COMMAND" ], so pre-setting it here causes bash
        // to skip its xterm*/screen* case and use our value instead.
        // User's .bashrc can still override this.
        setenv("PROMPT_COMMAND",
               "printf '\\033]0;%s@%s:%s\\007' "
               "\"${USER}\" \"${HOSTNAME%%.*}\" \"${PWD/#$HOME/\\~}\"",
               0);

        if (argv && argv[0]) {
            // Command provided - execute directly
            vlog("PTY child: execing '%s'\n", argv[0]);
            execvp(argv[0], argv);

            // If exec fails
            fprintf(stderr, "ERROR: Failed to exec '%s': %s\n", argv[0], strerror(errno));
            _exit(127);
        }

        // No command - run default shell
        const char *shell_to_exec = getenv("SHELL");
        if (!shell_to_exec) {
            shell_to_exec = "/bin/sh";
        }

        vlog("PTY child: execing shell '%s'\n", shell_to_exec);

        // Execute the shell as a login shell
        const char *shell_basename = strrchr(shell_to_exec, '/');
        if (shell_basename) {
            shell_basename++; // Skip the '/'
        } else {
            shell_basename = shell_to_exec;
        }

        // Create login shell name (prefix with -)
        char login_shell_name[256];
        snprintf(login_shell_name, sizeof(login_shell_name), "-%s", shell_basename);

        // Exec shell - use login shell convention
        execlp(shell_to_exec, login_shell_name, (char *)NULL);

        // If exec fails, try fallback
        fprintf(stderr, "ERROR: Failed to exec '%s': %s\n", shell_to_exec, strerror(errno));
        execlp("/bin/sh", "-sh", (char *)NULL);
        _exit(127);
    }

    // Parent process
    ctx->child_pid = pid;
    vlog("PTY created: master_fd=%d, child_pid=%d, size=%dx%d\n",
         ctx->master_fd, ctx->child_pid, cols, rows);
    /* What the child runs is otherwise invisible from outside the PTY: say it
     * in the host's log so a script that hangs on a shell can be diagnosed
     * without guessing which shell $SHELL named. */
    if (argv && argv[0])
        vlog("PTY command: %s\n", argv[0]);
    else
        vlog("PTY shell: $SHELL=%s\n",
             getenv("SHELL") ? getenv("SHELL") : "(unset)");

    return ctx;
}

void pty_destroy(PtyContext *ctx)
{
    if (!ctx)
        return;

    vlog("PTY destroy: master_fd=%d, child_pid=%d\n", ctx->master_fd, ctx->child_pid);

    // Close master fd first to signal EOF to child
    if (ctx->master_fd >= 0) {
        close(ctx->master_fd);
        ctx->master_fd = -1;
    }

    // Wait for child to exit (with timeout via SIGKILL)
    pthread_mutex_lock(&ctx->exit_lock);
    if (ctx->child_pid > 0) {
        int status;
        pid_t result = waitpid(ctx->child_pid, &status, WNOHANG);
        if (result == 0) {
            // Child still running, send SIGHUP then wait briefly
            kill(ctx->child_pid, SIGHUP);
            usleep(100000); // 100ms

            result = waitpid(ctx->child_pid, &status, WNOHANG);
            if (result == 0) {
                // Still running, force kill
                kill(ctx->child_pid, SIGKILL);
                waitpid(ctx->child_pid, &status, 0);
            }
        }
        ctx->child_pid = -1;
    }
    pthread_mutex_unlock(&ctx->exit_lock);
    pthread_mutex_destroy(&ctx->exit_lock);

    free(ctx);
}

ssize_t pty_write(PtyContext *ctx, const char *data, size_t len)
{
    if (!ctx || ctx->master_fd < 0 || !data || len == 0)
        return -1;

    // PTY master writes can be short — the line-discipline input buffer
    // is bounded (typically N_TTY_BUF_SIZE = 4096 bytes), and a paste
    // larger than that returns a partial count instead of blocking for
    // the whole buffer. Loop until everything is written so callers
    // never have to handle short writes themselves.
    size_t total = 0;
    while (total < len) {
        ssize_t n = write(ctx->master_fd, data + total, len - total);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            vlog("PTY write: %zu/%zu bytes, then %s\n", total, len,
                 strerror(errno));
            return total > 0 ? (ssize_t)total : -1;
        }
        if (n == 0)
            break;
        total += (size_t)n;
    }
    vlog("PTY write: %zu/%zu bytes\n", total, len);
    return (ssize_t)total;
}

ssize_t pty_read(PtyContext *ctx, char *buf, size_t bufsize)
{
    if (!ctx || ctx->master_fd < 0 || !buf || bufsize == 0)
        return -1;

    return read(ctx->master_fd, buf, bufsize);
}

int pty_resize(PtyContext *ctx, int rows, int cols, int width_px,
               int height_px)
{
    if (!ctx || ctx->master_fd < 0)
        return -1;
    if (width_px < 0)
        width_px = 0;
    if (height_px < 0)
        height_px = 0;
    if (rows == ctx->rows && cols == ctx->cols &&
        width_px == ctx->win_w_px && height_px == ctx->win_h_px)
        return 0; /* nothing moved — no ioctl, no SIGWINCH for the child */

    ctx->rows = rows;
    ctx->cols = cols;
    ctx->win_w_px = width_px;
    ctx->win_h_px = height_px;
    if (pty_push_winsize(ctx, rows, cols) < 0)
        return -1;
    vlog("PTY resized to %dx%d (%dx%d px)\n", cols, rows, width_px, height_px);
    return 0;
}

bool pty_is_running(PtyContext *ctx)
{
    if (!ctx)
        return false;

    bool running = false;
    pthread_mutex_lock(&ctx->exit_lock);
    if (ctx->child_pid > 0 && !ctx->exited) {
        int status;
        pid_t result = waitpid(ctx->child_pid, &status, WNOHANG);

        if (result == 0) {
            // Child still running
            running = true;
        } else if (result == ctx->child_pid) {
            // Child has exited
            vlog("PTY child exited: pid=%d, status=%d\n", ctx->child_pid, status);
            ctx->exit_status =
                WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
            ctx->exited = true;
            ctx->child_pid = -1;
        }
        // Error or no such child: not running, no status to record.
    }
    pthread_mutex_unlock(&ctx->exit_lock);
    return running;
}

int pty_poll_exit(PtyContext *ctx, int *out_status)
{
    if (!ctx)
        return -1;

    int result;
    pthread_mutex_lock(&ctx->exit_lock);
    if (ctx->exited) {
        result = 1;
    } else if (ctx->child_pid <= 0) {
        result = -1;
    } else {
        int status;
        pid_t pid = waitpid(ctx->child_pid, &status, WNOHANG);
        if (pid == 0) {
            result = 0;
        } else if (pid < 0) {
            result = -1;
        } else {
            ctx->exit_status = WIFEXITED(status) ? WEXITSTATUS(status)
                                                 : 128 + WTERMSIG(status);
            ctx->exited = true;
            ctx->child_pid = -1;
            result = 1;
        }
    }
    if (result == 1 && out_status)
        *out_status = ctx->exit_status;
    pthread_mutex_unlock(&ctx->exit_lock);
    return result;
}

int pty_get_master_fd(PtyContext *ctx)
{
    if (!ctx)
        return -1;
    return ctx->master_fd;
}

bool pty_reset_termios(PtyContext *ctx)
{
    if (!ctx || ctx->master_fd < 0 || !ctx->have_saved_termios)
        return false;

    if (tcsetattr(ctx->master_fd, TCSANOW, &ctx->saved_termios) != 0) {
        vlog("PTY: restoring terminal modes failed: %s\n", strerror(errno));
        return false;
    }

    vlog("PTY: terminal modes restored\n");
    return true;
}

int pty_get_fg_pgrp(PtyContext *ctx)
{
    if (!ctx || ctx->master_fd < 0)
        return -1;

    pid_t pgrp = tcgetpgrp(ctx->master_fd);
    if (pgrp < 0)
        return -1;
    return (int)pgrp;
}

bool pty_pgrp_alive(int pgrp)
{
    if (pgrp <= 0)
        return false;

    /* Signal the whole group with signal 0: the call only checks for
     * existence. EPERM means the group exists but is not ours to
     * signal — still alive. */
    if (kill(-pgrp, 0) == 0)
        return true;
    return errno == EPERM;
}

bool pty_get_child_cwd(PtyContext *ctx, char *buf, size_t bufsize)
{
    if (!ctx || !buf || bufsize == 0)
        return false;
    buf[0] = '\0';

    if (ctx->child_pid <= 0)
        return false;

    char proc_cwd[64];
    snprintf(proc_cwd, sizeof(proc_cwd), "/proc/%d/cwd", (int)ctx->child_pid);
    ssize_t cwd_len = readlink(proc_cwd, buf, bufsize - 1);
    if (cwd_len <= 0)
        return false;
    buf[cwd_len] = '\0';
    return true;
}
