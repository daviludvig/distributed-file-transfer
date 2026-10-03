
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
#include "receiver/config.h"
#include "receiver/control.h"

#include <signal.h>
#include <string.h>
#include <unistd.h>

static volatile sig_atomic_t g_stop = 0;

static void on_stop(int sig)
{
    (void)sig;
    g_stop = 1;
}

int main(int argc, char **argv)
{
    uft_log_init("receiver");
    net_init_failure_injection();

    receiver_config cfg;
    int code = config_parse(argc, argv, &cfg);
    if (code != 0) return code;

    int fd = net_udp_socket();
    if (fd < 0) return 1;
    if (net_bind(fd, cfg.port) != 0) return 1;

    LOG_INFO("listening on 0.0.0.0:%u, storing in %s", cfg.port, cfg.directory);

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

    control_loop(&cfg, fd, &g_stop);

    LOG_INFO("shutting down, in-flight sessions will continue until they finish or are killed");
    close(fd);
    return 0;
}
