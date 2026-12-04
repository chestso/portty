/*
 * portty — PTY child signal-disposition tests
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thomas Christensen
 */

/* The terminal's child starts with default SIGPIPE/SIGXFSZ, not the
 * terminal's own dispositions. The pair arrives ignored (the service
 * manager ignores SIGPIPE, SDL3 ignores SIGXFSZ at init), SIG_IGN
 * survives execve, and bash restores the inherited ignore in every
 * command it execs (reset_terminating_signals) — so without the reset
 * at spawn, `grep | head` in the shell reports write errors where dying
 * quietly is the convention.
 *
 * The probe is deterministic: the shell signals ITSELF. At SIG_DFL that
 * is a signal death (128 + sig); at SIG_IGN the kill is a no-op and the
 * shell exits 0. The test process plays the terminal: ignore, spawn,
 * restore BEFORE asserting (a failed assert must not leak the ignore
 * into later tests).
 */

#include "portty_pty.h"
#include "test_helpers.h"
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

/* Spawn `sh -c "kill -s <signame> $$"` on a real PTY and report its exit
 * status (128 + signal on a signal death). -1 when the spawn or the
 * exit wait failed. */
static int spawn_self_signal(const char *signame)
{
    char cmd[64];
    snprintf(cmd, sizeof(cmd), "kill -s %s $$", signame);
    char *argv[] = { "/bin/sh", "-c", cmd, NULL };

    /* Drop any notification left by an earlier child so the wait below
     * sees this test's signal. */
    pty_signal_drain(NULL);

    PtyContext *ctx = pty_create(24, 80, 0, 0, argv);
    if (!ctx)
        return -1;

    int status = -1;
    struct pollfd pfd = { .fd = pty_signal_get_fd(), .events = POLLIN };
    int rc;
    do {
        rc = poll(&pfd, 1, 5000);
    } while (rc < 0 && errno == EINTR);
    if (rc > 0) {
        pty_signal_drain(ctx);
        pty_poll_exit(ctx, &status);
    }
    pty_destroy(ctx);
    return status;
}

static void test_pty_child_sigpipe_is_default(void)
{
    void (*saved)(int) = signal(SIGPIPE, SIG_IGN);
    int status = spawn_self_signal("PIPE");
    signal(SIGPIPE, saved);
    ASSERT_EQ(status, 128 + SIGPIPE);
}

static void test_pty_child_sigxfsz_is_default(void)
{
    void (*saved)(int) = signal(SIGXFSZ, SIG_IGN);
    int status = spawn_self_signal("XFSZ");
    signal(SIGXFSZ, saved);
    ASSERT_EQ(status, 128 + SIGXFSZ);
}

int main(int argc, char *argv[])
{
    test_parse_args(argc, argv);

    if (pty_signal_init() != 0) {
        fprintf(stderr, "pty_signal_init failed\n");
        return 1;
    }

    printf("test_pty_sigdefault\n");
    RUN_TEST(test_pty_child_sigpipe_is_default);
    RUN_TEST(test_pty_child_sigxfsz_is_default);

    pty_signal_cleanup();
    TEST_SUMMARY();
}
