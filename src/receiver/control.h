#ifndef UFT_CONTROL_H
#define UFT_CONTROL_H

#include "receiver/config.h"

#include <signal.h>

/* Installs the SIGCHLD handler that reaps finished sessions and counts them.
 * Call once, before control_loop. */
void control_install_sigchld(void);

/* The parent's loop on the control port (PROTOCOL.md 4): validates each HELLO,
 * answers it with a HELLO_ACK and forks a child for the session. Never blocks
 * on a transfer. Returns 0 once a signal handler sets *stop. */
int control_loop(const receiver_config *cfg, int ctl_fd,
                 volatile sig_atomic_t *stop);

#endif /* UFT_CONTROL_H */
