#include "receiver/config.h"
#include "common/log.h"
#include "common/protocol.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void usage(const char *argv0)
{
    fprintf(stderr, "usage: %s [-p PORT] [-d DIRECTORY]\n", argv0);
    fprintf(stderr, "  defaults: PORT=%d, DIRECTORY=$HOME\n", UFT_DEFAULT_PORT);
}

int config_parse(int argc, char **argv, receiver_config *out)
{
    out->port      = UFT_DEFAULT_PORT;
    out->directory = getenv("HOME");
    if (out->directory == NULL) out->directory = ".";

    int opt;
    while ((opt = getopt(argc, argv, "p:d:h")) != -1) {
        switch (opt) {
            case 'p': out->port      = (uint16_t)atoi(optarg); break;
            case 'd': out->directory = optarg;                 break;
            default:  usage(argv[0]); return 2;
        }
    }

    /* Fail now, not after a 1 GB upload. errno separates "missing" from
     * "no permission": the two need different fixes from the operator. */
    if (access(out->directory, W_OK | X_OK) != 0) {
        if (errno == ENOENT)
            LOG_ERROR("directory %s does not exist", out->directory);
        else
            LOG_ERROR("directory %s is not usable: %s", out->directory, strerror(errno));
        return 1;
    }
    return 0;
}
