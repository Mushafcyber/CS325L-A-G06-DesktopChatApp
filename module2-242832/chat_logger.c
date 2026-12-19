/*
 * chat_logger.c - Member 2 (Muhammad Abdullah, 242832): history writer.
 *
 * chat_client forks+execs this process with a pipe as stdin. It is the only
 * writer of ~/.chatapp/history/<user>.log, so concurrent client threads never
 * race on the file. Each line is written with write() immediately (flushed to
 * the kernel) and the file rotates at 5 MB.
 */
#include "../common/io.h"
#include "../common/log.h"
#include "../common/protocol.h"
#include "../common/sig.h"
#include "../common/util.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define HISTORY_ROTATE_BYTES (5u * 1024u * 1024u)

static volatile sig_atomic_t g_stop = 0;

static void on_term(int signo)
{
    (void)signo;
    g_stop = 1;
}

static int open_history(const char *path)
{
    return open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
}

int main(int argc, char **argv)
{
    const char *user = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--user") == 0 && i + 1 < argc) {
            user = argv[++i];
        }
    }
    if (user == NULL || !chat_valid_user(user)) {
        fprintf(stderr, "chat_logger: invalid --user\n");
        return 2;
    }
    chat_log_init("chat_logger");
    ignore_sigpipe();

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_term;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);

    char home[512];
    if (chatapp_home(home, sizeof(home)) != 0) {
        return 1;
    }
    char dir[600], path[700], rotated[720];
    snprintf(dir, sizeof(dir), "%s/history", home);
    if (mkdir_p(dir, 0700) != 0) {
        LOGW("cannot create history dir %s: %s", dir, strerror(errno));
        return 1;
    }
    snprintf(path, sizeof(path), "%s/%s.log", dir, user);
    snprintf(rotated, sizeof(rotated), "%s.1", path);
    int fd = open_history(path);
    if (fd < 0) {
        LOGW("cannot open %s: %s", path, strerror(errno));
        return 1;
    }
    LOGI("logger ready user=%s path=%s pid=%d", user, path, (int)getpid());

    char *line = NULL;
    size_t cap = 0;
    for (;;) {
        errno = 0;
        ssize_t n = getline(&line, &cap, stdin);
        if (n < 0) {
            if (errno == EINTR && !g_stop) {
                clearerr(stdin);
                continue;
            }
            break;
        }
        if (n == 0) {
            continue;
        }
        if (line[n - 1] != '\n') {
            /* Keep one record per line even if the writer sent no newline. */
            if (n + 1 >= (ssize_t)cap) {
                char *nl = realloc(line, (size_t)n + 2);
                if (nl == NULL) {
                    continue;
                }
                line = nl;
                cap = (size_t)n + 2;
            }
            line[n++] = '\n';
            line[n] = '\0';
        }
        struct stat st;
        if (fstat(fd, &st) == 0 &&
            (uint64_t)st.st_size + (uint64_t)n > HISTORY_ROTATE_BYTES) {
            close(fd);
            unlink(rotated);
            if (rename(path, rotated) != 0) {
                LOGW("history rotation failed: %s", strerror(errno));
            }
            fd = open_history(path);
            if (fd < 0) {
                LOGW("cannot reopen %s: %s", path, strerror(errno));
                break;
            }
        }
        if (write_full(fd, line, (size_t)n) != (ssize_t)n) {
            LOGW("history write failed: %s", strerror(errno));
            break;
        }
    }
    free(line);
    if (fd >= 0) {
        fsync(fd);
        close(fd);
    }
    LOGI("logger exiting user=%s", user);
    return 0;
}
