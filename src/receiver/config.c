#include "receiver/config.h"
#include "common/log.h"
#include "common/protocol.h"
#include "common/net.h"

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

// /* atoi would turn "abc" into 0, which makes the kernel pick a random port,
//  * and the uint16_t cast turns 70000 into 4464. Same rule as the sender. */
// static int parse_port(const char *s, uint16_t *out)
// {
//     char *end;
//     errno = 0;
//     long v = strtol(s, &end, 10);
//     if (errno != 0 || end == s || *end != '\0' || v < 1 || v > 65535)
//         return -1;
//     *out = (uint16_t)v;
//     return 0;
// }

int config_parse(int argc, char **argv, receiver_config *out)
{
    out->port = UFT_DEFAULT_PORT;
    out->directory = getenv("HOME");
    if (out->directory == NULL)
        out->directory = ".";

    int opt;
    while ((opt = getopt(argc, argv, "p:d:h")) != -1)
    {
        switch (opt)
        {
        case 'p':
            if (parse_port(optarg, &out->port) != 0)
            {
                fprintf(stderr, "%s: invalid port '%s'\n", argv[0], optarg);
                usage(argv[0]);
                return 2;
            }
            break;
        case 'd':
            out->directory = optarg;
            break;
        default:
            usage(argv[0]);
            return 2;
        }
    }

    /* Fail now, not after a 1 GB upload. errno separates "missing" from
     * "no permission": the two need different fixes from the operator. */
    if (access(out->directory, W_OK | X_OK) != 0)
    {
        if (errno == ENOENT)
            LOG_ERROR("directory %s does not exist", out->directory);
        else
            LOG_ERROR("directory %s is not usable: %s", out->directory, strerror(errno));
        return 1;
    }
    return 0;
}
