#include "receiver/control.h"
#include "common/log.h"
#include "common/net.h"
#include "common/protocol.h"
#include "receiver/meta.h"
#include "receiver/session.h"

#include <errno.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/wait.h>

static uint32_t new_session_id(void)
{
    uint32_t id = 0;
    while (id == 0)  /* zero is reserved for HELLO */
        id = ((uint32_t)rand() << 16) ^ (uint32_t)rand();
    return id;
}

/* Each child holds a socket, an open .part and its own memory. Without a cap,
 * a burst of HELLOs forks until the machine runs out of something. Past it,
 * the sender is told to come back later. */
#define MAX_SESSIONS 32


/* Sessions alive right now = forked - reaped. Each counter has a single
 * writer, so none of them needs a lock: g_reaped belongs to the SIGCHLD
 * handler, the other two to the control loop. */
static volatile sig_atomic_t g_reaped = 0;
static unsigned long g_forked = 0;
static unsigned long g_reaped_by_loop = 0;

static unsigned long active_sessions(void)
{
    return g_forked - g_reaped_by_loop - (unsigned long)g_reaped;
}

/* Reaps every child that has exited. Signals are not queued: three children
 * exiting together may raise a single SIGCHLD, so loop until none is left.
 * waitpid may change errno, and the code this handler interrupted may be about
 * to read it, so errno is put back. */
static void on_sigchld(int sig)
{
    (void)sig;
    int saved = errno;
    while (waitpid(-1, NULL, WNOHANG) > 0)
        g_reaped++;
    errno = saved;
}

void control_install_sigchld(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_sigchld;
    /* No SA_RESTART, on purpose. A SIGTERM that lands while this handler
     * runs would otherwise be lost: the kernel restarts the interrupted
     * recvfrom, which blocks again, and the loop never sees its stop flag.
     * Without it, recvfrom returns EINTR and the loop checks the flag.
     * SA_NOCLDSTOP: a stopped child is not a finished one. */
    sa.sa_flags = SA_NOCLDSTOP;

    sigaction(SIGCHLD, &sa, NULL);
}

/* Recent handshakes, so a retransmitted HELLO gets the same HELLO_ACK instead
 * of a second child for the same .part. Fixed size and no
 * malloc: when every slot is taken, the oldest one is reused. */
#define HANDSHAKE_SLOTS 16

typedef struct {
    int            used;
    struct in_addr ip;          /* the sender's socket: address and port, */
    uint16_t       port;        /* both kept in network byte order */
    uint32_t       file_crc32;
    uint64_t       file_size;
    char           name[UFT_MAX_NAME_LEN + 1];
    uft_hello_ack  ack;         /* replayed verbatim on a hit */
    pid_t          pid;         /* the child's process ID */
    uint64_t       at_s;        /* CLOCK_MONOTONIC seconds */
} handshake_entry;

static handshake_entry g_handshakes[HANDSHAKE_SLOTS];

static uint64_t now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec;
}

/* The entry for this exact HELLO -- same sender socket, same file -- if it is
 * younger than SESSION_IDLE_S. Older ones belong to sessions that are over. */
static const handshake_entry *handshake_find(const struct sockaddr_in *from,
                                             const uft_hello *h)
{
    uint64_t now = now_s();
    for (int i = 0; i < HANDSHAKE_SLOTS; i++) {
        const handshake_entry *e = &g_handshakes[i];
        if (e->used && now - e->at_s < UFT_SESSION_IDLE_S &&
            e->ip.s_addr == from->sin_addr.s_addr && e->port == from->sin_port &&
            e->file_crc32 == h->file_crc32 && e->file_size == h->file_size)
            return e;
    }
    return NULL;
}

/* Remembers a handshake in a free slot, or over the oldest one. */
static void handshake_record(const struct sockaddr_in *from, const uft_hello *h,
                             const uft_hello_ack *ack, pid_t pid)
{
    handshake_entry *slot = &g_handshakes[0];
    for (int i = 0; i < HANDSHAKE_SLOTS; i++) {
        handshake_entry *e = &g_handshakes[i];
        /* A new child got this pid, so the old holder is long gone. */
        if (e->used && e->pid == pid) e->used = 0;
        if (!e->used) { slot = e; break; }
        if (e->at_s < slot->at_s) slot = e;
    }
    *slot = (handshake_entry){
        .used = 1, .ip = from->sin_addr, .port = from->sin_port,
        .file_crc32 = h->file_crc32, .file_size = h->file_size,
        .ack = *ack, .pid = pid, .at_s = now_s(),
    };
    memcpy(slot->name, h->name, sizeof slot->name);
}

/* The same file from the same host, but from another socket: the sender was
 * restarted, and the child of its previous run sits idle on the same .part
 * for up to SESSION_IDLE_S. Stop that child now, so the new sender can resume
 * at once instead of waiting it out. */
static void handshake_supersede(const struct sockaddr_in *from,
                                const uft_hello *h, const char *who)
{
    for (int i = 0; i < HANDSHAKE_SLOTS; i++) {
        handshake_entry *e = &g_handshakes[i];
        if (!e->used || e->ip.s_addr != from->sin_addr.s_addr ||
            e->port == from->sin_port || e->file_crc32 != h->file_crc32 ||
            e->file_size != h->file_size || strcmp(e->name, h->name) != 0)
            continue;

        /* 0: still running, stop it. The pid itself: it had just exited
         * and this call reaped it before the SIGCHLD handler could, so it is
         * counted here. -1 (ECHILD): reaped already, and the pid may now
         * belong to another process, so it must not be signalled. */
        pid_t w = waitpid(e->pid, NULL, WNOHANG);
        if (w == 0) {
            LOG_INFO("%s restarted the upload of %s: stopping session %08x (pid %d)",
                     who, h->name, e->ack.session_id, (int)e->pid);
            kill(e->pid, SIGTERM);
        } else if (w == e->pid) {
            g_reaped_by_loop++;
        }
        e->used = 0;
    }
}

static void send_error(int fd, const struct sockaddr_in *to, uint16_t code,
                       const char *msg)
{
    uint8_t out[UFT_MAX_DATAGRAM];
    ssize_t n = uft_pack_err(out, sizeof out, 0, code, msg);
    if (n > 0) net_send(fd, to, out, (size_t)n);
}

/* Everything from a validated HELLO through to the fork, for one datagram.
 * Any failure is logged, answered with ERR when the sender can act on it,
 * and leaves the parent ready for the next HELLO. */
static void handle_hello(const receiver_config *cfg, int ctl_fd,
                         const struct sockaddr_in *from, const char *who,
                         const uft_hello *h)
{

    /* The HELLO_ACK was lost and the sender asked again. Answer with the same
     * one: a second child would fight the first over the same .part. */
    const handshake_entry *seen = handshake_find(from, h);
    if (seen != NULL) {
        uint8_t again[UFT_MAX_DATAGRAM];
        ssize_t n = uft_pack_hello_ack(again, sizeof again, &seen->ack);
        if (n > 0) net_send(ctl_fd, from, again, (size_t)n);
        LOG_INFO("repeated HELLO from %s, same HELLO_ACK: session=%08x",
                 who, seen->ack.session_id);
        return;
    }
    if (active_sessions() >= MAX_SESSIONS) {
        LOG_WARN("refusing HELLO from %s: %lu sessions already running",
                 who, active_sessions());
        send_error(ctl_fd, from, UFT_ERR_SESSION_BUSY,
                   "receiver is at its session limit, try again later");
        return;
    }
    handshake_supersede(from, h, who);

    /*
     * Create a new UDP socket for the data transfer.
     */
    int data_fd = net_udp_socket();
    if (data_fd < 0) {
        LOG_WARN("cannot create data socket for %s", who);
        send_error(ctl_fd, from, UFT_ERR_INTERNAL, "cannot create data socket");
        return;
    }

    /* Bind to port 0 so the kernel picks a free port. The parent does this
    * before forking because it needs the number for the HELLO_ACK. */

    if (net_bind(data_fd, 0) != 0) {
        LOG_WARN("cannot bind data socket for %s", who);
        send_error(ctl_fd, from, UFT_ERR_INTERNAL, "cannot bind data socket");
        close(data_fd);
        return;
    }

    /*
     * Get the port number of the data socket.
     */
    uint16_t data_port = 0;
    if (net_local_port(data_fd, &data_port) != 0) {
        LOG_WARN("cannot get data port for %s", who);
        send_error(ctl_fd, from, UFT_ERR_INTERNAL, "cannot get data port");
        close(data_fd);
        return;
    }

    uft_hello_ack ack = {
        .session_id  = new_session_id(),
        .data_port   = data_port,
        .block_size  = UFT_BLOCK_SIZE,
        .resume_from = resume_point_for(cfg->directory, h)
    };

    uint8_t out[UFT_MAX_DATAGRAM];
    ssize_t olen = uft_pack_hello_ack(out, sizeof out, &ack);
    if (olen < 0) {
        LOG_WARN("cannot pack HELLO_ACK for %s", who);
        send_error(ctl_fd, from, UFT_ERR_INTERNAL, "cannot pack HELLO_ACK");
        close(data_fd);
        return;
    }

    if (net_send(ctl_fd, from, out, (size_t)olen) < 0) {
        LOG_WARN("cannot send HELLO_ACK to %s: %s", who, strerror(errno));
        close(data_fd);
        return;
    }

    LOG_INFO("HELLO_ACK to %s: session=%08x port=%u resume_from=%" PRIu64,
             who, ack.session_id, ack.data_port, ack.resume_from);

    pid_t pid = fork();

    if (pid < 0) {
        LOG_WARN("cannot fork for %s: %s", who, strerror(errno));
        close(data_fd);
        return;
    }

    if (pid == 0) {
        /* child */
        close(ctl_fd); /* closes the listening socket, therefore he does not dispute with his parent */

        /*
        * Ctrl-C is delivered to the whole foreground process group, and the handler
        * was inherited through fork(). An in-flight transfer must not die with the
        * parent, so the child opts out of SIGINT.
        */
        struct sigaction ignore_stop_sa;
        memset(&ignore_stop_sa, 0, sizeof ignore_stop_sa);
        ignore_stop_sa.sa_handler = SIG_IGN;
        sigaction(SIGINT, &ignore_stop_sa, NULL);

        /*
        * on_stop was inherited for SIGTERM too, and in the child it only sets a
        * flag nobody reads: the signal would be swallowed. Restore the default,
        * so SIGTERM to a specific child really is a request to stop that transfer.
        */
        struct sigaction default_sa;
        memset(&default_sa, 0, sizeof default_sa);
        default_sa.sa_handler = SIG_DFL;
        sigaction(SIGTERM, &default_sa, NULL);

        srand((unsigned int)time(NULL) ^ (unsigned int)getpid());
        int rc = session_run(data_fd, from, ack.session_id, h, cfg->directory,
                            ack.resume_from);
        close(data_fd);
        _exit(rc < 0 ? 1 : 0); /* exit without flushing parent's buffers */
    }

    /* parent */
    g_forked++;
    handshake_record(from, h, &ack, pid);
    close(data_fd); /* closes the data socket, therefore he does not dispute with his child */
    LOG_INFO("session %08x forked as pid %d on port %u (%lu active)",
            ack.session_id, (int)pid, data_port, active_sessions());
}

int control_loop(const receiver_config *cfg, int ctl_fd,
                 volatile sig_atomic_t *stop)
{
    while (!*stop) {
        uint8_t            in[UFT_MAX_DATAGRAM];
        struct sockaddr_in from;
        char               who[64];

        ssize_t n = net_recv_intr(ctl_fd, &from, in, sizeof in);
        if (n < 0 && errno == EINTR) continue;  /* signal arrived, check *stop */
        if (n <= 0) continue;   /* no timeout on the control socket */

        net_addr_str(&from, who, sizeof who);

        uft_packet p;
        int rc = uft_unpack(in, (size_t)n, &p);
        if (rc != 0) {
            LOG_WARN("dropping malformed datagram from %s (code %d)", who, rc);
            continue;
        }

        if (p.type != UFT_HELLO) {
            LOG_WARN("unexpected %s from %s on the control port",
                     uft_type_name(p.type), who);
            continue;
        }

        uft_hello hello;
        if (uft_parse_hello(&p, &hello) != 0) {
            LOG_WARN("rejecting malformed HELLO from %s", who);
            send_error(ctl_fd, &from, UFT_ERR_BAD_REQUEST, "malformed HELLO");
            continue;
        }

        LOG_INFO("HELLO from %s: name=%s size=%" PRIu64 " crc32=%08x block=%u",
                 who, hello.name, hello.file_size, hello.file_crc32,
                 hello.block_size);

        handle_hello(cfg, ctl_fd, &from, who, &hello);
    }
    /* The children are not stopped: each owns its transfer and finishes it
     * (#5). Say how many are left, so the operator knows what is running. */
    LOG_INFO("shutting down, %lu sessions still running until they finish or are killed",
             active_sessions());
    return 0;
}
