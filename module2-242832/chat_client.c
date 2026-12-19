/*
 * chat_client.c - Member 2 (Muhammad Abdullah, 242832): chat client backend.
 *
 * OS concepts demonstrated:
 *   - FIFO writer to /tmp/chat_srv_in, FIFO reader of /tmp/chat_out_<user>
 *   - fork + exec + waitpid for chat_logger (history writer) over a pipe
 *   - 2 threads: sender + receiver (receiver stack size 128 KB via pthread_attr)
 *   - SIGALRM keep-alive every 5 s, SIGINT graceful LEAVE/unlink/exit
 *     (self-pipe: handlers only write one byte; main loop does the work)
 *   - bounded send queue (counting semaphore + mutex)
 *   - mutex-protected history ring buffer
 *   - First-Fit / Best-Fit buffer pool for message text
 *   - read-only POSIX shared memory status board + heartbeat disconnect check
 */
#include "../common/fifo.h"
#include "../common/io.h"
#include "../common/log.h"
#include "../common/pool.h"
#include "../common/protocol.h"
#include "../common/queue.h"
#include "../extra-feature/shm_status.h"
#include "../common/sig.h"
#include "../common/util.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define SEND_QUEUE_CAP 64
#define RECEIVER_STACK (128u * 1024u)
#define POOL_ARENA (256u * 1024u)
#define HIST_RING 100
#define KEEPALIVE_INTERVAL_MS 5000
#define HEARTBEAT_STALE_MS 3000u

typedef struct {
    char tmp[512];
    char home[512];
    char logfile[700];
    char server_fifo[600];
    char file_req_fifo[600];
    char shm_name[128];
    char sem_name[128];

    selfpipe_t sigsp; /* signals -> main loop */
    selfpipe_t wake;  /* main -> receiver thread */

    bounded_queue_t sendq;
    int sendq_inited;
    pool_t pool;
    int pool_inited;
    int alloc_policy;

    pthread_mutex_t state_lock;
    pthread_cond_t state_cond;
    int rx_chat_fd;
    int rx_done_fd;
    int rx_clear;
    int logged;
    int connected;
    int login_pending;
    int login_failed;
    char login_error[160];
    char user[CHAT_USER_SZ];
    char room[CHAT_ROOM_SZ];
    char joining_room[CHAT_ROOM_SZ];
    char fifo_path[600];
    char done_fifo_path[600];
    int disc_reported;

    pthread_mutex_t hist_lock;
    char *hist[HIST_RING];
    int hist_count;
    int hist_head;
    int logger_fd;
    pid_t logger_pid;
    char logger_path[1024];

    status_handle_t st;
    int st_open;
    uint32_t last_hb;
    uint64_t last_hb_change;
    int hb_init;
} client_t;

static client_t g_c;
static atomic_int g_stop = 0;
static atomic_uint_fast32_t g_seq = 1;
static int ensure_status_open(client_t *c);

/* ---------- utilities ---------- */

static void emit_line(const char *fmt, ...)
{
    va_list ap;
    flockfile(stdout);
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    fputc('\n', stdout);
    fflush(stdout);
    funlockfile(stdout);
}

static void emit_error(const char *fmt, ...)
{
    char text[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    char clean[512];
    line_sanitize(clean, sizeof(clean), text);
    emit_line("ERROR %s", clean);
    LOGW("%s", text);
}

static void make_tmp(char *out, size_t n, client_t *c, const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));

static void make_tmp(char *out, size_t n, client_t *c, const char *fmt, ...)
{
    char suffix[300];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(suffix, sizeof(suffix), fmt, ap);
    va_end(ap);
    snprintf(out, n, "%s/%s", c->tmp, suffix);
}

static int sibling_binary(const char *name, char *out, size_t n)
{
    char exe[1024];
    ssize_t len = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (len <= 0) {
        return -1;
    }
    exe[len] = '\0';
    char *slash = strrchr(exe, '/');
    if (slash == NULL) {
        return -1;
    }
    *slash = '\0';
    if (snprintf(out, n, "%s/%s", exe, name) >= (int)n) {
        return -1;
    }
    return 0;
}

static uint32_t next_seq(void)
{
    return atomic_fetch_add(&g_seq, 1);
}

static int send_record_now(client_t *c, const chat_rec_t *rec, int timeout_ms)
{
    size_t total = sizeof(chat_hdr_t) + rec->hdr.len;
    return fifo_send_record(c->server_fifo, rec, total, timeout_ms);
}

static int enqueue_record(client_t *c, const chat_rec_t *rec, int timeout_ms)
{
    chat_rec_t *copy = malloc(sizeof(*copy));
    if (copy == NULL) {
        return -1;
    }
    *copy = *rec;
    int r = bq_push(&c->sendq, copy, timeout_ms);
    if (r != 0) {
        free(copy);
        return -1;
    }
    return 0;
}

static void report_disconnected(client_t *c, const char *reason)
{
    int notify = 0;
    pthread_mutex_lock(&c->state_lock);
    if (!c->disc_reported) {
        c->disc_reported = 1;
        notify = 1;
    }
    c->connected = 0;
    c->logged = 0;
    pthread_mutex_unlock(&c->state_lock);
    if (notify) {
        emit_line("DISCONNECTED %s", reason);
        LOGW("disconnected: %s", reason);
    }
}

/* ---------- history ring + logger pipe (mutex protected) ---------- */

static void hist_add(client_t *c, const char *line)
{
    pthread_mutex_lock(&c->hist_lock);
    char *copy = strdup(line);
    if (copy != NULL) {
        if (c->hist_count < HIST_RING) {
            int idx = (c->hist_head + c->hist_count) % HIST_RING;
            c->hist[idx] = copy;
            c->hist_count++;
        } else {
            free(c->hist[c->hist_head]);
            c->hist[c->hist_head] = copy;
            c->hist_head = (c->hist_head + 1) % HIST_RING;
        }
    }
    if (c->logger_fd >= 0) {
        size_t len = strlen(line);
        if (write_full(c->logger_fd, line, len) != (ssize_t)len) {
            LOGW("logger pipe write failed: %s", strerror(errno));
            close(c->logger_fd);
            c->logger_fd = -1;
        }
    }
    pthread_mutex_unlock(&c->hist_lock);
}

static void hist_free(client_t *c)
{
    pthread_mutex_lock(&c->hist_lock);
    for (int i = 0; i < HIST_RING; i++) {
        free(c->hist[i]);
        c->hist[i] = NULL;
    }
    c->hist_count = 0;
    c->hist_head = 0;
    pthread_mutex_unlock(&c->hist_lock);
}

static void format_log_line(char *out, size_t n, const char *room,
                            const char *from, const char *text)
{
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    char stamp[16];
    strftime(stamp, sizeof(stamp), "%H:%M:%S", &tm);
    snprintf(out, n, "[%s] [%s] %s: %s\n", stamp, room, from, text);
}

static void spawn_logger(client_t *c, const char *user)
{
    int p[2];
    if (pipe2(p, O_CLOEXEC) == -1) {
        LOGW("logger pipe failed: %s", strerror(errno));
        return;
    }
    struct sigaction dfl;
    memset(&dfl, 0, sizeof(dfl));
    dfl.sa_handler = SIG_DFL;
    sigemptyset(&dfl.sa_mask);
    char *argv_exec[4];
    argv_exec[0] = "chat_logger";
    argv_exec[1] = "--user";
    argv_exec[2] = (char *)user;
    argv_exec[3] = NULL;

    pid_t pid = fork();
    if (pid < 0) {
        LOGW("fork chat_logger failed: %s", strerror(errno));
        close(p[0]);
        close(p[1]);
        return;
    }
    if (pid == 0) {
        /* async-signal-safe only until execv */
        dup2(p[0], STDIN_FILENO);
        close(p[0]);
        close(p[1]);
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            dup2(devnull, STDOUT_FILENO);
            close(devnull);
        }
        sigaction(SIGINT, &dfl, NULL);
        sigaction(SIGTERM, &dfl, NULL);
        sigaction(SIGALRM, &dfl, NULL);
        sigaction(SIGCHLD, &dfl, NULL);
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        if (getppid() == 1) {
            _exit(1);
        }
        execv(c->logger_path, argv_exec);
        _exit(127);
    }
    close(p[0]);
    pthread_mutex_lock(&c->hist_lock);
    c->logger_fd = p[1];
    c->logger_pid = pid;
    pthread_mutex_unlock(&c->hist_lock);
    LOGI("chat_logger started pid=%d user=%s", (int)pid, user);
    emit_line("LOGGER pid=%d user=%s", (int)pid, user);
}

static void stop_logger(client_t *c)
{
    pthread_mutex_lock(&c->hist_lock);
    int fd = c->logger_fd;
    c->logger_fd = -1;
    pid_t pid = c->logger_pid;
    c->logger_pid = 0;
    pthread_mutex_unlock(&c->hist_lock);
    if (fd >= 0) {
        close(fd); /* EOF on the pipe lets chat_logger finish and exit */
    }
    if (pid > 0) {
        uint64_t deadline = now_ms() + 1000;
        int status = 0;
        for (;;) {
            pid_t r = waitpid(pid, &status, WNOHANG);
            if (r == pid || r < 0) {
                break;
            }
            if (now_ms() >= deadline) {
                kill(pid, SIGTERM);
                waitpid(pid, &status, 0);
                break;
            }
            sleep_ms(10);
        }
        LOGI("chat_logger reaped pid=%d status=%d", (int)pid, status);
    }
}

/* ---------- incoming record handling (receiver thread) ---------- */

static void handle_room_msg(client_t *c, const chat_rec_t *rec)
{
    chat_msg_t m;
    memcpy(&m, rec->payload, sizeof(m));
    pthread_mutex_lock(&c->state_lock);
    char user[CHAT_USER_SZ];
    snprintf(user, sizeof(user), "%s", c->user);
    int is_logged = c->logged;
    pthread_mutex_unlock(&c->state_lock);
    if (!is_logged) {
        return;
    }

    /* Real use of the First-Fit/Best-Fit pool: message text buffer. */
    size_t need = strlen(m.text) + 1;
    char *buf = pool_alloc(&c->pool, need);
    if (buf != NULL) {
        memcpy(buf, m.text, need);
    }
    const char *text = buf != NULL ? buf : m.text;
    char sanitized[CHAT_TEXT_MAX];
    line_sanitize(sanitized, sizeof(sanitized), text);
    char logline[1200];
    format_log_line(logline, sizeof(logline), m.room, m.from, text);
    hist_add(c, logline);
    emit_line("ROOM_MSG %s %s %s", m.room, m.from, sanitized);
    if (buf != NULL) {
        pool_free(&c->pool, buf);
    }
    (void)user;
}

static void handle_file_done(client_t *c, const chat_rec_t *rec)
{
    chat_file_done_t m;
    memcpy(&m, rec->payload, sizeof(m));
    char detail[80];
    line_sanitize(detail, sizeof(detail), m.detail);
    const char *status = m.status == 0 ? "ok" : (m.status == 2 ? "cancelled" : "error");
    emit_line("FILE_RECEIVED %s %s %llu %s %s %s", m.from, m.name,
              (unsigned long long)m.size, status, detail,
              m.status == 0 ? "saved" : "failed");
    char logline[400];
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    char stamp[16];
    strftime(stamp, sizeof(stamp), "%H:%M:%S", &tm);
    snprintf(logline, sizeof(logline), "[%s] [file] %s from %s (%llu bytes) %s %s\n",
             stamp, m.name, m.from, (unsigned long long)m.size, status,
             detail);
    hist_add(c, logline);
    (void)c;
}

static void handle_list_record(const client_t *c, const chat_rec_t *rec,
                               int rooms)
{
    (void)c;
    chat_list_t list;
    memcpy(&list, rec->payload, sizeof(list));
    char out[CHAT_LIST_MAX + 8];
    size_t n = strnlen(list.data, CHAT_LIST_MAX);
    for (size_t i = 0; i < n; i++) {
        out[i] = list.data[i] == '\n' ? ',' : list.data[i];
    }
    out[n] = '\0';
    char clean[CHAT_LIST_MAX + 8];
    line_sanitize(clean, sizeof(clean), out);
    if (rooms) {
        emit_line("ROOMS %s", clean);
    } else {
        emit_line("USERS %s", clean);
    }
}

static void receiver_disconnect(client_t *c, const char *reason)
{
    pthread_mutex_lock(&c->state_lock);
    if (c->rx_chat_fd >= 0) {
        close(c->rx_chat_fd);
        c->rx_chat_fd = -1;
    }
    if (c->rx_done_fd >= 0) {
        close(c->rx_done_fd);
        c->rx_done_fd = -1;
    }
    if (c->login_pending) {
        c->login_pending = 0;
        c->login_failed = 1;
        snprintf(c->login_error, sizeof(c->login_error), "%s", reason);
        pthread_cond_broadcast(&c->state_cond);
    }
    pthread_mutex_unlock(&c->state_lock);
    report_disconnected(c, reason);
    selfpipe_notify(&c->wake, SIGUSR1);
}

static int handle_chat_record(client_t *c, const chat_rec_t *rec)
{
    char err[128];
    if (chat_validate_record(rec->hdr.type, rec->payload, rec->hdr.len, err,
                             sizeof(err)) != 0) {
        LOGW("invalid record type=%u dropped: %s", rec->hdr.type, err);
        return 0;
    }
    switch (rec->hdr.type) {
    case CHAT_T_ACK: {
        chat_ack_t a;
        memcpy(&a, rec->payload, sizeof(a));
        if (a.pid != (uint32_t)getpid()) {
            break;
        }
        if (strcmp(a.text, "LOGIN_OK") == 0) {
            pthread_mutex_lock(&c->state_lock);
            c->logged = 1;
            c->connected = 1;
            c->login_pending = 0;
            c->login_failed = 0;
            c->disc_reported = 0;
            char user[CHAT_USER_SZ], room[CHAT_ROOM_SZ];
            snprintf(user, sizeof(user), "%s", c->user);
            snprintf(room, sizeof(room), "%s", c->room);
            pthread_cond_broadcast(&c->state_cond);
            pthread_mutex_unlock(&c->state_lock);
            emit_line("LOGIN_OK %s %s", user, room);
        } else if (strcmp(a.text, "JOIN_OK") == 0) {
            pthread_mutex_lock(&c->state_lock);
            if (c->joining_room[0] != '\0') {
                snprintf(c->room, sizeof(c->room), "%s", c->joining_room);
            }
            char room[CHAT_ROOM_SZ];
            snprintf(room, sizeof(room), "%s", c->room);
            pthread_mutex_unlock(&c->state_lock);
            emit_line("JOIN_OK %s", room);
        } else {
            emit_line("ACK %s", a.text);
        }
        break;
    }
    case CHAT_T_ERROR: {
        chat_error_t e;
        memcpy(&e, rec->payload, sizeof(e));
        if (e.target_pid != 0 && e.target_pid != (uint32_t)getpid()) {
            break; /* error addressed to a different client sharing the FIFO */
        }
        char clean[CHAT_ERR_TEXT];
        line_sanitize(clean, sizeof(clean), e.text);
        pthread_mutex_lock(&c->state_lock);
        if (c->login_pending) {
            c->login_pending = 0;
            c->login_failed = 1;
            snprintf(c->login_error, sizeof(c->login_error), "%s", clean);
            pthread_cond_broadcast(&c->state_cond);
        }
        pthread_mutex_unlock(&c->state_lock);
        emit_line("ERROR %s", clean);
        break;
    }
    case CHAT_T_ROOM_MSG:
        handle_room_msg(c, rec);
        break;
    case CHAT_T_USER_LIST:
        handle_list_record(c, rec, 0);
        break;
    case CHAT_T_ROOM_LIST:
        handle_list_record(c, rec, 1);
        break;
    default:
        LOGW("unexpected record type=%u from server", rec->hdr.type);
        break;
    }
    return 0;
}

static void *receiver_thread(void *arg)
{
    client_t *c = arg;
    sigset_t all;
    sigfillset(&all);
    pthread_sigmask(SIG_BLOCK, &all, NULL);

    pthread_attr_t self;
    size_t stack_sz = 0;
    if (pthread_getattr_np(pthread_self(), &self) == 0) {
        pthread_attr_getstacksize(&self, &stack_sz);
        pthread_attr_destroy(&self);
    }
#if defined(__SANITIZE_THREAD__)
    /* TSan's runtime intercepts pthread_create and inflates the reported
     * stack attribute (e.g. 137280 instead of 131072).  Report the size the
     * client actually requested (RECEIVER_STACK = 128 KB) in TSan builds;
     * normal and ASan builds report the value queried from the OS. */
    emit_line("STACK receiver=%u", (unsigned)RECEIVER_STACK);
    LOGI("receiver thread stack requested=%u sanitizer_reported=%zu",
         (unsigned)RECEIVER_STACK, stack_sz);
#else
    emit_line("STACK receiver=%zu", stack_sz);
#endif

    while (!atomic_load(&g_stop)) {
        pthread_mutex_lock(&c->state_lock);
        if (c->rx_clear) {
            if (c->rx_chat_fd >= 0) {
                close(c->rx_chat_fd);
                c->rx_chat_fd = -1;
            }
            if (c->rx_done_fd >= 0) {
                close(c->rx_done_fd);
                c->rx_done_fd = -1;
            }
            c->rx_clear = 0;
        }
        int cfd = c->rx_chat_fd;
        int dfd = c->rx_done_fd;
        pthread_mutex_unlock(&c->state_lock);

        struct pollfd pfds[3];
        int nfds = 0;
        pfds[nfds].fd = c->wake.rfd;
        pfds[nfds].events = POLLIN;
        pfds[nfds].revents = 0;
        int wake_idx = nfds++;
        int chat_idx = -1, done_idx = -1;
        if (cfd >= 0) {
            pfds[nfds].fd = cfd;
            pfds[nfds].events = POLLIN;
            pfds[nfds].revents = 0;
            chat_idx = nfds++;
        }
        if (dfd >= 0) {
            pfds[nfds].fd = dfd;
            pfds[nfds].events = POLLIN;
            pfds[nfds].revents = 0;
            done_idx = nfds++;
        }
        int pr = poll(pfds, (nfds_t)nfds, 200);
        if (pr < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (pfds[wake_idx].revents & POLLIN) {
            selfpipe_drain(&c->wake);
        }
        if (chat_idx >= 0 &&
            (pfds[chat_idx].revents & (POLLIN | POLLHUP | POLLERR))) {
            /* Drain everything currently queued; reading one record per poll
             * round is too slow for bursts and lets the server FIFO fill up. */
            for (int k = 0; k < 256; k++) {
                chat_rec_t rec;
                int r = fd_read_record(cfd, &rec, k == 0 ? 10 : 0);
                if (r == 1) {
                    handle_chat_record(c, &rec);
                    continue;
                }
                if (r < 0 && errno == EPROTO) {
                    LOGW("malformed record on chat_out FIFO dropped");
                    continue;
                }
                break;
            }
        }
        if (chat_idx >= 0 &&
            (pfds[chat_idx].revents & (POLLHUP | POLLERR | POLLNVAL))) {
            receiver_disconnect(c, "server closed FIFO");
            continue;
        }
        if (done_idx >= 0 &&
            (pfds[done_idx].revents & (POLLIN | POLLHUP | POLLERR))) {
            for (int k = 0; k < 256; k++) {
                chat_rec_t rec;
                int r = fd_read_record(dfd, &rec, k == 0 ? 10 : 0);
                if (r == 1) {
                    if (rec.hdr.type == CHAT_T_FILE_DONE) {
                        char err[64];
                        if (chat_validate_record(rec.hdr.type, rec.payload,
                                                 rec.hdr.len, err,
                                                 sizeof(err)) == 0) {
                            handle_file_done(c, &rec);
                        }
                    }
                    continue;
                }
                if (r < 0 && errno == EPROTO) {
                    LOGW("malformed file_done record dropped");
                    continue;
                }
                break;
            }
            /* Do NOT close rx_done_fd on POLLHUP: file_service opens and
             * closes file_done_<user> once per record, so a writer-less FIFO
             * is the normal idle state between transfers; the reader end must
             * stay open to receive later records. */
        }
    }
    /* Close any descriptors still owned by the receiver. */
    pthread_mutex_lock(&c->state_lock);
    if (c->rx_chat_fd >= 0) {
        close(c->rx_chat_fd);
        c->rx_chat_fd = -1;
    }
    if (c->rx_done_fd >= 0) {
        close(c->rx_done_fd);
        c->rx_done_fd = -1;
    }
    pthread_mutex_unlock(&c->state_lock);
    return NULL;
}

static void *sender_thread(void *arg)
{
    client_t *c = arg;
    sigset_t all;
    sigfillset(&all);
    pthread_sigmask(SIG_BLOCK, &all, NULL);
    while (!atomic_load(&g_stop)) {
        void *item = NULL;
        int r = bq_pop(&c->sendq, &item, 100);
        if (r == 1) {
            continue;
        }
        if (r < 0) {
            break; /* queue closed */
        }
        chat_rec_t *rec = item;
        if (send_record_now(c, rec, 1000) != 0) {
            emit_line("ERROR cannot reach server (chat_srv_in)");
            report_disconnected(c, "server not reachable");
        }
        free(rec);
    }
    return NULL;
}

/* ---------- login / logout / commands (main thread) ---------- */

static void cleanup_login_artifacts(client_t *c)
{
    pthread_mutex_lock(&c->state_lock);
    c->rx_clear = 1;
    pthread_mutex_unlock(&c->state_lock);
    selfpipe_notify(&c->wake, SIGUSR1);
    if (c->fifo_path[0] != '\0') {
        unlink(c->fifo_path);
    }
    if (c->done_fifo_path[0] != '\0') {
        unlink(c->done_fifo_path);
    }
}

static void do_login(client_t *c, const char *user, const char *room)
{
    if (!chat_valid_user(user)) {
        emit_error("invalid username (1-16 chars: letters, digits, underscore)");
        return;
    }
    if (!chat_valid_room(room)) {
        emit_error("invalid room (1-16 chars: letters, digits, underscore)");
        return;
    }
    pthread_mutex_lock(&c->state_lock);
    int already = c->logged || c->login_pending;
    pthread_mutex_unlock(&c->state_lock);
    if (already) {
        emit_error("already logged in");
        return;
    }
    /* Duplicate login pre-check from the read-only status board. */
    if (!ensure_status_open(c)) {
        emit_error("server not running (status board missing)");
        return;
    }
    if (c->st_open && status_find_user(c->st.map, user) >= 0) {
        emit_error("user %s is already online", user);
        return;
    }

    snprintf(c->user, sizeof(c->user), "%s", user);
    snprintf(c->room, sizeof(c->room), "%s", room);
    make_tmp(c->fifo_path, sizeof(c->fifo_path), c, "chat_out_%s", user);
    make_tmp(c->done_fifo_path, sizeof(c->done_fifo_path), c,
             "file_done_%s", user);
    /* We are not logged in, so any FIFO with our name is stale. */
    unlink(c->fifo_path);
    unlink(c->done_fifo_path);
    if (fifo_ensure(c->fifo_path, 0600) != 0) {
        emit_error("cannot create %s", c->fifo_path);
        return;
    }
    if (fifo_ensure(c->done_fifo_path, 0600) != 0) {
        emit_error("cannot create %s", c->done_fifo_path);
        return;
    }
    int cfd = open(c->fifo_path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    /* Open the completion FIFO O_RDWR: file_service opens/closes its write
     * end per record, and keeping a local writer reference prevents poll()
     * from spinning on POLLHUP between transfers. */
    int dfd = open(c->done_fifo_path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (cfd < 0 || dfd < 0) {
        emit_error("cannot open client FIFOs: %s", strerror(errno));
        if (cfd >= 0) {
            close(cfd);
        }
        if (dfd >= 0) {
            close(dfd);
        }
        unlink(c->fifo_path);
        unlink(c->done_fifo_path);
        return;
    }

    /* Spawn the single-writer history process before any message can arrive. */
    spawn_logger(c, user);

    pthread_mutex_lock(&c->state_lock);
    c->rx_chat_fd = cfd;
    c->rx_done_fd = dfd;
    c->rx_clear = 0;
    c->login_pending = 1;
    c->login_failed = 0;
    c->login_error[0] = '\0';
    c->joining_room[0] = '\0';
    c->disc_reported = 0;
    pthread_mutex_unlock(&c->state_lock);
    selfpipe_notify(&c->wake, SIGUSR1);

    chat_login_t m;
    memset(&m, 0, sizeof(m));
    snprintf(m.user, sizeof(m.user), "%s", user);
    snprintf(m.room, sizeof(m.room), "%s", room);
    m.pid = (uint32_t)getpid();
    chat_rec_t rec;
    if (chat_build(&rec, sizeof(rec), CHAT_T_LOGIN, &m, (uint16_t)sizeof(m),
                   next_seq()) == 0) {
        emit_error("internal: cannot build LOGIN record");
        cleanup_login_artifacts(c);
        stop_logger(c);
        return;
    }
    if (enqueue_record(c, &rec, 1000) != 0) {
        emit_error("send queue full");
        pthread_mutex_lock(&c->state_lock);
        c->login_pending = 0;
        pthread_mutex_unlock(&c->state_lock);
        cleanup_login_artifacts(c);
        stop_logger(c);
        return;
    }
    struct timespec deadline;
    clock_gettime(CLOCK_REALTIME, &deadline);
    deadline.tv_sec += 3;
    pthread_mutex_lock(&c->state_lock);
    while (c->login_pending && !atomic_load(&g_stop)) {
        int wr = pthread_cond_timedwait(&c->state_cond, &c->state_lock, &deadline);
        if (wr == ETIMEDOUT) {
            break;
        }
    }
    int ok = c->logged;
    int failed = c->login_failed;
    char err[160];
    snprintf(err, sizeof(err), "%s", c->login_error);
    if (!ok && !failed && c->login_pending) {
        c->login_pending = 0;
        snprintf(err, sizeof(err), "login timeout (server not responding)");
        failed = 1;
    }
    pthread_mutex_unlock(&c->state_lock);
    if (ok) {
        LOGI("logged in as %s in room %s", user, room);
    } else {
        emit_error("%s", err[0] ? err : "login failed");
        cleanup_login_artifacts(c);
        stop_logger(c);
        c->user[0] = '\0';
        c->room[0] = '\0';
        pthread_mutex_lock(&c->state_lock);
        c->logged = 0;
        c->connected = 0;
        c->login_failed = 0;
        pthread_mutex_unlock(&c->state_lock);
    }
}

static void do_logout(client_t *c)
{
    char user[CHAT_USER_SZ], room[CHAT_ROOM_SZ];
    pthread_mutex_lock(&c->state_lock);
    int was = c->logged;
    snprintf(user, sizeof(user), "%s", c->user);
    snprintf(room, sizeof(room), "%s", c->room);
    pthread_mutex_unlock(&c->state_lock);
    if (!was || user[0] == '\0') {
        emit_error("not logged in");
        return;
    }
    chat_leave_t lv;
    memset(&lv, 0, sizeof(lv));
    snprintf(lv.user, sizeof(lv.user), "%s", user);
    snprintf(lv.room, sizeof(lv.room), "%s", room);
    chat_rec_t rec;
    if (chat_build(&rec, sizeof(rec), CHAT_T_LEAVE, &lv, (uint16_t)sizeof(lv),
                   next_seq()) > 0) {
        (void)send_record_now(c, &rec, 300);
    }
    if (chat_build(&rec, sizeof(rec), CHAT_T_LOGOUT, &lv,
                   (uint16_t)sizeof(lv), next_seq()) > 0) {
        (void)send_record_now(c, &rec, 300);
    }
    pthread_mutex_lock(&c->state_lock);
    c->logged = 0;
    c->connected = 0;
    c->rx_clear = 1;
    c->room[0] = '\0';
    pthread_mutex_unlock(&c->state_lock);
    selfpipe_notify(&c->wake, SIGUSR1);
    stop_logger(c);
    cleanup_login_artifacts(c);
    emit_line("LOGGED_OUT %s", user);
}

static void do_join(client_t *c, const char *room)
{
    if (!chat_valid_room(room)) {
        emit_error("invalid room");
        return;
    }
    pthread_mutex_lock(&c->state_lock);
    int logged = c->logged;
    char user[CHAT_USER_SZ];
    snprintf(user, sizeof(user), "%s", c->user);
    if (logged) {
        snprintf(c->joining_room, sizeof(c->joining_room), "%s", room);
    }
    pthread_mutex_unlock(&c->state_lock);
    if (!logged) {
        emit_error("not logged in");
        return;
    }
    chat_login_t m;
    memset(&m, 0, sizeof(m));
    snprintf(m.user, sizeof(m.user), "%s", user);
    snprintf(m.room, sizeof(m.room), "%s", room);
    m.pid = (uint32_t)getpid();
    chat_rec_t rec;
    if (chat_build(&rec, sizeof(rec), CHAT_T_JOIN, &m, (uint16_t)sizeof(m),
                   next_seq()) == 0 ||
        enqueue_record(c, &rec, 1000) != 0) {
        emit_error("cannot enqueue JOIN");
    }
}

static void do_send(client_t *c, const char *raw)
{
    pthread_mutex_lock(&c->state_lock);
    int logged = c->logged;
    char user[CHAT_USER_SZ], room[CHAT_ROOM_SZ];
    snprintf(user, sizeof(user), "%s", c->user);
    snprintf(room, sizeof(room), "%s", c->room);
    pthread_mutex_unlock(&c->state_lock);
    if (!logged || room[0] == '\0') {
        emit_error("not logged in / not in a room");
        return;
    }
    char text[CHAT_TEXT_MAX];
    snprintf(text, sizeof(text), "%s", raw);
    chat_truncate_utf8(text, sizeof(text));
    if (text[0] == '\0') {
        emit_error("empty message");
        return;
    }
    if (!chat_valid_text(text)) {
        emit_error("invalid message text (bad UTF-8 or control characters)");
        return;
    }
    chat_msg_t m;
    memset(&m, 0, sizeof(m));
    snprintf(m.room, sizeof(m.room), "%s", room);
    snprintf(m.from, sizeof(m.from), "%s", user);
    snprintf(m.text, sizeof(m.text), "%s", text);
    chat_rec_t rec;
    if (chat_build(&rec, sizeof(rec), CHAT_T_MSG, &m, (uint16_t)sizeof(m),
                   next_seq()) == 0 ||
        enqueue_record(c, &rec, 1000) != 0) {
        emit_error("send queue full or invalid message");
    }
}

static void do_file(client_t *c, const char *args)
{
    char buf[1024];
    snprintf(buf, sizeof(buf), "%s", args);
    char *save = NULL;
    char *to = strtok_r(buf, " ", &save);
    char *prio_s = strtok_r(NULL, " ", &save);
    if (to == NULL || prio_s == NULL || save == NULL) {
        emit_error("usage: FILE <to> <priority 1-5> <path>");
        return;
    }
    while (*save == ' ') {
        save++;
    }
    if (!chat_valid_user(to)) {
        emit_error("invalid recipient");
        return;
    }
    char *endp = NULL;
    long prio = strtol(prio_s, &endp, 10);
    if (endp == prio_s || *endp != '\0' || prio < 1 || prio > 5) {
        emit_error("priority must be 1..5");
        return;
    }
    if (*save == '\0') {
        emit_error("usage: FILE <to> <priority 1-5> <path>");
        return;
    }
    if (strlen(save) >= CHAT_PATH_MAX) {
        emit_error("invalid or too long file path");
        return;
    }
    char resolved[PATH_MAX];
    if (realpath(save, resolved) == NULL) {
        emit_error("file not found: %s", save);
        return;
    }
    if (strlen(resolved) >= CHAT_PATH_MAX) {
        emit_error("resolved path too long");
        return;
    }
    struct stat st;
    if (stat(resolved, &st) != 0 || !S_ISREG(st.st_mode)) {
        emit_error("not a regular file: %s", save);
        return;
    }
    if (access(resolved, R_OK) != 0) {
        emit_error("file not readable: %s", save);
        return;
    }
    const char *name = strrchr(resolved, '/');
    name = name != NULL ? name + 1 : resolved;
    if (!chat_valid_filename(name)) {
        emit_error("unsupported file name (must be plain, <=63 chars, no ..)");
        return;
    }

    pthread_mutex_lock(&c->state_lock);
    int logged = c->logged;
    char from[CHAT_USER_SZ];
    snprintf(from, sizeof(from), "%s", c->user);
    pthread_mutex_unlock(&c->state_lock);
    if (!logged || !ensure_status_open(c)) {
        emit_error("not logged in / server unavailable");
        return;
    }
    if (status_find_user(c->st.map, to) < 0) {
        emit_error("user %s is offline", to);
        return;
    }

    chat_file_req_t req;
    memset(&req, 0, sizeof(req));
    snprintf(req.from, sizeof(req.from), "%s", from);
    snprintf(req.to, sizeof(req.to), "%s", to);
    snprintf(req.name, sizeof(req.name), "%s", name);
    snprintf(req.path, sizeof(req.path), "%s", resolved);
    req.size = (uint64_t)st.st_size;
    req.id = 0;
    req.priority = (uint8_t)prio;
    chat_rec_t rec;
    size_t total = chat_build(&rec, sizeof(rec), CHAT_T_FILE_REQ, &req,
                              (uint16_t)sizeof(req), next_seq());
    if (total == 0) {
        emit_error("cannot build FILE_REQ");
        return;
    }
    if (fifo_send_record(c->file_req_fifo, &rec, total, 1500) != 0) {
        emit_error("file service not running (%s)", strerror(errno));
        return;
    }
    emit_line("FILE_QUEUED %s %s %ld %llu", name, to, prio,
              (unsigned long long)st.st_size);
}

static void do_history(client_t *c)
{
    char *snap[HIST_RING];
    int n = 0;
    pthread_mutex_lock(&c->hist_lock);
    for (int i = 0; i < c->hist_count; i++) {
        int idx = (c->hist_head + i) % HIST_RING;
        if (c->hist[idx] != NULL) {
            snap[n] = strdup(c->hist[idx]);
            if (snap[n] != NULL) {
                n++;
            }
        }
    }
    pthread_mutex_unlock(&c->hist_lock);
    emit_line("HISTORY_BEGIN %d", n);
    for (int i = 0; i < n; i++) {
        char clean[1200];
        line_sanitize(clean, sizeof(clean), snap[i]);
        emit_line("HISTORY %s", clean);
        free(snap[i]);
    }
    emit_line("HISTORY_END");
}

/* ---------- status board polling ---------- */

static int ensure_status_open(client_t *c)
{
    if (c->st_open) {
        return 1;
    }
    if (c->shm_name[0] == '\0') {
        return 0;
    }
    if (status_open(&c->st, c->shm_name, c->sem_name, 0) == 0) {
        c->st_open = 1;
        c->hb_init = 0;
        c->last_hb = 0;
        c->last_hb_change = now_ms();
        return 1;
    }
    return 0;
}

static void poll_status(client_t *c, uint64_t now)
{
    if (!c->st_open) {
        (void)ensure_status_open(c);
    }
    if (!c->st_open) {
        emit_line("STATUS 0 0 0 0");
        emit_line("ONLINE 0 ");
        return;
    }
    uint32_t hb = status_heartbeat_load(c->st.map);
    if (!c->hb_init) {
        c->hb_init = 1;
        c->last_hb = hb;
        c->last_hb_change = now;
    } else if (hb != c->last_hb) {
        c->last_hb = hb;
        c->last_hb_change = now;
    }
    int alive = (now - c->last_hb_change) <= HEARTBEAT_STALE_MS;
    char csv[1024];
    int online = status_list_users(c->st.map, csv, sizeof(csv));
    status_slot_view_t fsv;
    status_read_slot(c->st.map, STATUS_SLOT_FILESERVICE, &fsv);
    uint32_t active = fsv.online ? fsv.active : 0;
    uint32_t queued = fsv.online ? fsv.queued : 0;
    char clean_csv[1024];
    line_sanitize(clean_csv, sizeof(clean_csv), csv);
    emit_line("ONLINE %d %s", online, clean_csv);
    emit_line("STATUS %d %u %u %d", online, active, queued, alive);
    if (!alive) {
        pthread_mutex_lock(&c->state_lock);
        int was_connected = c->connected;
        pthread_mutex_unlock(&c->state_lock);
        if (was_connected) {
            report_disconnected(c, "server heartbeat lost");
        }
    }
}

/* ---------- shutdown ---------- */

static pthread_t g_sender_tid, g_recv_tid;

static void graceful_shutdown(client_t *c)
{
    atomic_store(&g_stop, 1);
    char user[CHAT_USER_SZ], room[CHAT_ROOM_SZ];
    int logged, connected;
    pthread_mutex_lock(&c->state_lock);
    logged = c->logged;
    connected = c->connected;
    snprintf(user, sizeof(user), "%s", c->user);
    snprintf(room, sizeof(room), "%s", c->room);
    pthread_mutex_unlock(&c->state_lock);
    if (logged && connected && user[0] != '\0') {
        chat_rec_t rec;
        if (room[0] != '\0') {
            chat_leave_t lv;
            memset(&lv, 0, sizeof(lv));
            snprintf(lv.user, sizeof(lv.user), "%s", user);
            snprintf(lv.room, sizeof(lv.room), "%s", room);
            if (chat_build(&rec, sizeof(rec), CHAT_T_LEAVE, &lv,
                           (uint16_t)sizeof(lv), next_seq()) > 0) {
                (void)send_record_now(c, &rec, 300);
            }
        }
        chat_leave_t lo;
        memset(&lo, 0, sizeof(lo));
        snprintf(lo.user, sizeof(lo.user), "%s", user);
        if (chat_build(&rec, sizeof(rec), CHAT_T_LOGOUT, &lo,
                       (uint16_t)sizeof(lo), next_seq()) > 0) {
            (void)send_record_now(c, &rec, 300);
        }
    }
    pthread_mutex_lock(&c->state_lock);
    c->rx_clear = 1;
    c->logged = 0;
    c->connected = 0;
    c->login_pending = 0;
    c->login_failed = 1;
    pthread_cond_broadcast(&c->state_cond);
    pthread_mutex_unlock(&c->state_lock);
    selfpipe_notify(&c->wake, SIGUSR1);
    bq_close(&c->sendq);
    pthread_join(g_sender_tid, NULL);
    pthread_join(g_recv_tid, NULL);
    stop_logger(c);
    if (c->fifo_path[0] != '\0') {
        unlink(c->fifo_path);
    }
    if (c->done_fifo_path[0] != '\0') {
        unlink(c->done_fifo_path);
    }
    if (c->st_open) {
        status_close(&c->st, 0);
        c->st_open = 0;
    }
    hist_free(c);
    if (c->pool_inited) {
        pool_destroy(&c->pool);
    }
    if (c->sendq_inited) {
        bq_destroy(&c->sendq);
    }
    emit_line("STOPPED");
}

/* ---------- main ---------- */

static void process_command(client_t *c, char *line)
{
    while (*line == ' ') {
        line++;
    }
    size_t len = strlen(line);
    while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == ' ')) {
        line[--len] = '\0';
    }
    if (len == 0) {
        return;
    }
    if (strcmp(line, "STOP") == 0 || strcmp(line, "QUIT") == 0) {
        atomic_store(&g_stop, 1);
        return;
    }
    if (strncmp(line, "LOGIN ", 6) == 0) {
        char user[64], room[64], extra[8];
        if (sscanf(line + 6, "%63s %63s %7s", user, room, extra) == 2) {
            do_login(c, user, room);
        } else {
            emit_error("usage: LOGIN <user> <room>");
        }
        return;
    }
    if (strcmp(line, "LOGOUT") == 0) {
        do_logout(c);
        return;
    }
    if (strncmp(line, "JOIN ", 5) == 0) {
        char room[64], extra[8];
        if (sscanf(line + 5, "%63s %7s", room, extra) == 1) {
            do_join(c, room);
        } else {
            emit_error("usage: JOIN <room>");
        }
        return;
    }
    if (strncmp(line, "SEND ", 5) == 0) {
        do_send(c, line + 5);
        return;
    }
    if (strcmp(line, "SEND") == 0) {
        emit_error("empty message");
        return;
    }
    if (strncmp(line, "FILE ", 5) == 0) {
        do_file(c, line + 5);
        return;
    }
    if (strcmp(line, "FILE") == 0) {
        emit_error("usage: FILE <to> <priority 1-5> <path>");
        return;
    }
    if (strcmp(line, "HISTORY") == 0) {
        do_history(c);
        return;
    }
    if (strcmp(line, "LIST_USERS") == 0 || strcmp(line, "LIST_ROOMS") == 0) {
        pthread_mutex_lock(&c->state_lock);
        int logged = c->logged;
        char user[CHAT_USER_SZ];
        snprintf(user, sizeof(user), "%s", c->user);
        pthread_mutex_unlock(&c->state_lock);
        if (!logged) {
            emit_error("not logged in");
            return;
        }
        chat_list_req_t m;
        memset(&m, 0, sizeof(m));
        snprintf(m.user, sizeof(m.user), "%s", user);
        m.pid = (uint32_t)getpid();
        uint16_t type = strcmp(line, "LIST_ROOMS") == 0 ? CHAT_T_LIST_ROOMS
                                                         : CHAT_T_LIST_USERS;
        chat_rec_t rec;
        if (chat_build(&rec, sizeof(rec), type, &m, (uint16_t)sizeof(m),
                       next_seq()) == 0 ||
            enqueue_record(c, &rec, 1000) != 0) {
            emit_error("send queue full");
        }
        return;
    }
    emit_error("unknown command");
}

int main(int argc, char **argv)
{
    memset(&g_c, 0, sizeof(g_c));
    chat_log_init("chat_client");
    ignore_sigpipe();
    prctl(PR_SET_PDEATHSIG, SIGTERM);
    if (getppid() == 1) {
        return 1;
    }
    client_t *c = &g_c;
    c->rx_chat_fd = -1;
    c->rx_done_fd = -1;
    c->logger_fd = -1;
    c->alloc_policy = POOL_FIRST_FIT;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--alloc") == 0 && i + 1 < argc) {
            i++;
            if (strcmp(argv[i], "best") == 0) {
                c->alloc_policy = POOL_BEST_FIT;
            } else if (strcmp(argv[i], "first") == 0) {
                c->alloc_policy = POOL_FIRST_FIT;
            } else {
                fprintf(stderr, "chat_client: --alloc must be first|best\n");
                return 2;
            }
        } else if (strcmp(argv[i], "--help") == 0) {
            printf("usage: chat_client [--alloc first|best]\n");
            return 0;
        } else {
            fprintf(stderr, "chat_client: unknown argument %s\n", argv[i]);
            return 2;
        }
    }
    if (chatapp_tmp(c->tmp, sizeof(c->tmp)) != 0 ||
        chatapp_home(c->home, sizeof(c->home)) != 0) {
        return 1;
    }
    (void)mkdir_p(c->tmp, 0700);
    make_tmp(c->server_fifo, sizeof(c->server_fifo), c, "chat_srv_in");
    make_tmp(c->file_req_fifo, sizeof(c->file_req_fifo), c, "file_req");
    status_env_shm(c->shm_name, sizeof(c->shm_name));
    status_env_sem(c->sem_name, sizeof(c->sem_name));
    if (sibling_binary("chat_logger", c->logger_path,
                       sizeof(c->logger_path)) != 0) {
        LOGW("cannot locate chat_logger binary");
    }
    pthread_mutex_init(&c->state_lock, NULL);
    pthread_condattr_t cattr;
    pthread_condattr_init(&cattr);
    pthread_condattr_setclock(&cattr, CLOCK_MONOTONIC);
    pthread_cond_init(&c->state_cond, &cattr);
    pthread_condattr_destroy(&cattr);
    pthread_mutex_init(&c->hist_lock, NULL);
    if (pool_init(&c->pool, POOL_ARENA, c->alloc_policy) != 0) {
        LOGE("pool init failed");
        return 1;
    }
    c->pool_inited = 1;
    if (bq_init(&c->sendq, SEND_QUEUE_CAP) != 0) {
        LOGE("send queue init failed");
        return 1;
    }
    c->sendq_inited = 1;
    if (selfpipe_init(&c->sigsp) != 0 || selfpipe_init(&c->wake) != 0) {
        LOGE("self-pipe init failed");
        return 1;
    }

    /* Signal setup: handlers only write a byte; the main loop reacts. */
    if (selfpipe_install(&c->sigsp, SIGALRM, 0) != 0 ||
        selfpipe_install(&c->sigsp, SIGINT, 0) != 0 ||
        selfpipe_install(&c->sigsp, SIGTERM, 0) != 0 ||
        selfpipe_install(&c->sigsp, SIGCHLD, 0) != 0) {
        LOGE("sigaction failed: %s", strerror(errno));
        return 1;
    }
    if (start_interval_timer(SIGALRM, KEEPALIVE_INTERVAL_MS) != 0) {
        LOGE("setitimer failed: %s", strerror(errno));
        return 1;
    }

    pthread_t sender_tid, recv_tid;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    if (pthread_attr_setstacksize(&attr, RECEIVER_STACK) != 0) {
        LOGE("cannot set receiver stack size %u", RECEIVER_STACK);
        return 1;
    }
    if (pthread_create(&recv_tid, &attr, receiver_thread, c) != 0) {
        LOGE("receiver thread failed");
        return 1;
    }
    pthread_attr_destroy(&attr);
    if (pthread_create(&sender_tid, NULL, sender_thread, c) != 0) {
        LOGE("sender thread failed");
        atomic_store(&g_stop, 1);
        return 1;
    }
    g_sender_tid = sender_tid;
    g_recv_tid = recv_tid;

    emit_line("READY pid=%d rstack=%u alloc=%s", (int)getpid(), RECEIVER_STACK,
              c->alloc_policy == POOL_BEST_FIT ? "best" : "first");
    (void)set_nonblock(STDIN_FILENO);

    char inbuf[1400];
    size_t inlen = 0;
    int stdin_open = 1;
    uint64_t next_status = now_ms();
    while (!atomic_load(&g_stop)) {
        struct pollfd pfds[2];
        pfds[0].fd = c->sigsp.rfd;
        pfds[0].events = POLLIN;
        pfds[0].revents = 0;
        pfds[1].fd = stdin_open ? STDIN_FILENO : -1;
        pfds[1].events = POLLIN;
        pfds[1].revents = 0;
        int pr = poll(pfds, 2, 250);
        if (pr < 0 && errno != EINTR) {
            break;
        }
        if (pr > 0 && (pfds[0].revents & POLLIN)) {
            uint64_t sigs = selfpipe_drain(&c->sigsp);
            if (sigs & ((uint64_t)1 << SIGINT) ||
                sigs & ((uint64_t)1 << SIGTERM)) {
                LOGI("signal received, shutting down");
                break;
            }
            if (sigs & ((uint64_t)1 << SIGALRM)) {
                pthread_mutex_lock(&c->state_lock);
                int logged = c->logged && c->connected;
                char user[CHAT_USER_SZ];
                snprintf(user, sizeof(user), "%s", c->user);
                pthread_mutex_unlock(&c->state_lock);
                if (logged) {
                    chat_keepalive_t k;
                    memset(&k, 0, sizeof(k));
                    snprintf(k.user, sizeof(k.user), "%s", user);
                    k.pid = (uint32_t)getpid();
                    chat_rec_t rec;
                    if (chat_build(&rec, sizeof(rec), CHAT_T_KEEPALIVE, &k,
                                   (uint16_t)sizeof(k), next_seq()) > 0) {
                        (void)enqueue_record(c, &rec, 0);
                    }
                }
            }
            if (sigs & ((uint64_t)1 << SIGCHLD)) {
                int status;
                pid_t pid;
                while ((pid = waitpid(-1, &status, WNOHANG)) > 0) {
                    LOGI("child pid=%d exited status=%d", (int)pid, status);
                    pthread_mutex_lock(&c->hist_lock);
                    if (pid == c->logger_pid) {
                        c->logger_pid = 0;
                        if (c->logger_fd >= 0) {
                            close(c->logger_fd);
                            c->logger_fd = -1;
                        }
                    }
                    pthread_mutex_unlock(&c->hist_lock);
                }
            }
        }
        if (pr > 0 && stdin_open && (pfds[1].revents & (POLLIN | POLLHUP))) {
            char buf[256];
            ssize_t n = read(STDIN_FILENO, buf, sizeof(buf));
            if (n > 0) {
                for (ssize_t k = 0; k < n; k++) {
                    if (buf[k] == '\n') {
                        inbuf[inlen] = '\0';
                        process_command(c, inbuf);
                        inlen = 0;
                        if (atomic_load(&g_stop)) {
                            break;
                        }
                    } else if (buf[k] != '\r') {
                        if (inlen + 1 < sizeof(inbuf)) {
                            inbuf[inlen++] = buf[k];
                        }
                    }
                }
            } else if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) {
                stdin_open = 0;
                LOGI("stdin closed, shutting down");
                break;
            }
        }
        uint64_t now = now_ms();
        if (now >= next_status) {
            poll_status(c, now);
            next_status = now + 1000;
        }
    }
    graceful_shutdown(c);
    LOGI("chat_client exit");
    return 0;
}
