
 /*
 * INE5418 - Distributed Computing - 2026/2
 * Assignment 1: Distributed File Transfer
 *
 * Davi Ludvig Longen Machado    (23100473)
 * Clara Rosa Oliveira Goncalves (22103511)
 * Julia Macedo de Castro        (23250860)
 *
 * Upload server. The parent process owns the control port and never blocks
 * on a transfer; each session will run in its own forked child.
 */
#include "common/log.h"
#include "common/net.h"
#include "common/protocol.h"
#include "receiver/meta.h"
#include "receiver/session.h"

#include <errno.h>
#include <inttypes.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <sys/wait.h>

static volatile sig_atomic_t g_stop = 0;

static void on_stop(int sig)
{
    (void)sig;
    g_stop = 1;
}

static void usage(const char *argv0)
{
    fprintf(stderr, "usage: %s [-p PORT] [-d DIRECTORY]\n", argv0);
    fprintf(stderr, "  defaults: PORT=%d, DIRECTORY=$HOME\n", UFT_DEFAULT_PORT);
}

static uint32_t new_session_id(void)
{
    uint32_t id = 0;
    while (id == 0)  /* zero is reserved for HELLO */
        id = ((uint32_t)rand() << 16) ^ (uint32_t)rand();
    return id;
}

static void send_error(int fd, const struct sockaddr_in *to, uint16_t code,
                       const char *msg)
{
    uint8_t payload[4 + 200];
    size_t  mlen = strlen(msg);
    if (mlen > 200) mlen = 200;

    payload[0] = (uint8_t)(code >> 8);      payload[1] = (uint8_t)code;
    payload[2] = (uint8_t)(mlen >> 8);      payload[3] = (uint8_t)mlen;
    memcpy(payload + 4, msg, mlen);

    uft_packet p = {
        .type = UFT_ERR, .flags = 0,
        .payload_len = (uint16_t)(4 + mlen),
        .session_id = 0, .seq = 0, .payload = payload
    };

    uint8_t out[UFT_MAX_DATAGRAM];
    ssize_t n = uft_pack(&p, out, sizeof out);
    if (n > 0) net_send(fd, to, out, (size_t)n);
}

int main(int argc, char **argv)
{
    uft_log_init("receiver");
    net_init_failure_injection();

    uint16_t    port = UFT_DEFAULT_PORT;
    const char *dir  = getenv("HOME");
    if (dir == NULL) dir = ".";

    int opt;
    while ((opt = getopt(argc, argv, "p:d:h")) != -1) {
        switch (opt) {
            case 'p': port = (uint16_t)atoi(optarg); break;
            case 'd': dir  = optarg;                 break;
            default:  usage(argv[0]); return 2;
        }
    }

    /* Fail now, not after a 1 GB upload. errno separates "missing" from
     * "no permission": the two need different fixes from the operator. */
    if (access(dir, W_OK | X_OK) != 0) {
        if (errno == ENOENT)
            LOG_ERROR("directory %s does not exist", dir);
        else
            LOG_ERROR("directory %s is not usable: %s", dir, strerror(errno));
        return 1;
    }

    int fd = net_udp_socket();
    if (fd < 0) return 1;
    if (net_bind(fd, port) != 0) return 1;

    LOG_INFO("listening on 0.0.0.0:%u, storing in %s", port, dir);

    /* SIGCHLD's default action already ignores the signal, but still leaves a
    * zombie in the process table. Setting SIG_IGN explicitly tells the kernel
    * to reap children automatically, so no zombie is ever created.
    * Issue #13 replaces this with a real handler once we need to count
    * active sessions. 
    */
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = SIG_IGN;
    sigaction(SIGCHLD, &sa, NULL);

    struct sigaction stop_sa;
    memset(&stop_sa, 0, sizeof stop_sa);
    stop_sa.sa_handler = on_stop;
    sigaction(SIGINT, &stop_sa, NULL);
    sigaction(SIGTERM, &stop_sa, NULL);

    while (!g_stop) {
        uint8_t            in[UFT_MAX_DATAGRAM];
        struct sockaddr_in from;
        char               who[64];

        ssize_t n = net_recv_intr(fd, &from, in, sizeof in);
        if (n < 0 && errno == EINTR) continue;  /* signal arrived, check g_stop */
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
            send_error(fd, &from, UFT_ERR_BAD_REQUEST, "malformed HELLO");
            continue;
        }

        LOG_INFO("HELLO from %s: name=%s size=%" PRIu64 " crc32=%08x block=%u",
                 who, hello.name, hello.file_size, hello.file_crc32,
                 hello.block_size);

        /*
         * Create a new UDP socket for the data transfer.
         */
        int data_fd = net_udp_socket();
        if (data_fd < 0) {
            LOG_WARN("cannot create data socket for %s", who);
            send_error(fd, &from, UFT_ERR_INTERNAL, "cannot create data socket");
            continue;
        }

        /* Bind to port 0 so the kernel picks a free port. The parent does this
        * before forking because it needs the number for the HELLO_ACK. */

        if (net_bind(data_fd, 0) != 0) {
            LOG_WARN("cannot bind data socket for %s", who);
            send_error(fd, &from, UFT_ERR_INTERNAL, "cannot bind data socket");
            close(data_fd);
            continue;
        }

        /*
         * Get the port number of the data socket.
         */
        uint16_t data_port = 0;
        if (net_local_port(data_fd, &data_port) != 0) {
            LOG_WARN("cannot get data port for %s", who);
            send_error(fd, &from, UFT_ERR_INTERNAL, "cannot get data port");
            close(data_fd);
            continue;
        }

        uft_hello_ack ack = {
            .session_id  = new_session_id(),
            .data_port   = data_port,
            .block_size  = UFT_BLOCK_SIZE,
            .resume_from = resume_point_for(dir, &hello)
        };

        uint8_t out[UFT_MAX_DATAGRAM];
        ssize_t olen = uft_pack_hello_ack(out, sizeof out, &ack);
        if (olen < 0) {
            LOG_WARN("cannot pack HELLO_ACK for %s", who);
            send_error(fd, &from, UFT_ERR_INTERNAL, "cannot pack HELLO_ACK");
            close(data_fd);
            continue;
        }

        if (net_send(fd, &from, out, (size_t)olen) < 0) {
            LOG_WARN("cannot send HELLO_ACK to %s: %s", who, strerror(errno));
            close(data_fd);
            continue;
        }

        LOG_INFO("HELLO_ACK to %s: session=%08x port=%u resume_from=%" PRIu64,
                 who, ack.session_id, ack.data_port, ack.resume_from);

        pid_t pid = fork();

        if (pid < 0) {
            LOG_WARN("cannot fork for %s: %s", who, strerror(errno));
            close(data_fd);
            continue;
        }

        if (pid == 0) {
            /* child */
            close(fd); /* closes the listening socket, therefore he does not dispute with his parent */

            /*
            * Ctrl-C is delivered to the whole foreground process group, and the handler
            * was inherited through fork(). An in-flight transfer must not die with the
            * parent, so the child opts out of SIGINT. SIGTERM is left alone: sending it
            * to a specific child is a deliberate request to stop that transfer.
            */
            struct sigaction ignore_stop_sa;
            memset(&ignore_stop_sa, 0, sizeof ignore_stop_sa);
            ignore_stop_sa.sa_handler = SIG_IGN;
            sigaction(SIGINT, &ignore_stop_sa, NULL);

            srand((unsigned int)time(NULL) ^ (unsigned int)getpid());
            int rc = session_run(data_fd, &from, ack.session_id, &hello, dir);
            close(data_fd);
            _exit(rc < 0 ? 1 : 0); /* exit without flushing parent's buffers */
        }

        /* parent */
        close(data_fd); /* closes the data socket, therefore he does not dispute with his child */
        LOG_INFO("session %08x forked as pid %d on port %u",
                ack.session_id, (int)pid, data_port);
    }

    LOG_INFO("shutting down, in-flight sessions will continue until they finish or are killed");
    close(fd);
    return 0;
}
