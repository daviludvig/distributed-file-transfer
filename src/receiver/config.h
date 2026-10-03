#ifndef UFT_CONFIG_H
#define UFT_CONFIG_H

#include <stdint.h>

typedef struct {
    uint16_t    port;
    const char *directory;  /* points into argv or the environment */
} receiver_config;

/* Fills *out from the command line and checks that the directory is usable.
 * Returns 0, or the exit code for main() after printing the reason. */
int config_parse(int argc, char **argv, receiver_config *out);

#endif /* UFT_CONFIG_H */
