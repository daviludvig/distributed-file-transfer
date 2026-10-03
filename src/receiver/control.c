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
    close(data_fd); /* closes the data socket, therefore he does not dispute with his child */
    LOG_INFO("session %08x forked as pid %d on port %u",
            ack.session_id, (int)pid, data_port);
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
    return 0;
}
