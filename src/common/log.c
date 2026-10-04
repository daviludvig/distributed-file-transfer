#include "common/log.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <stdint.h>

static uft_log_level  g_level  = UFT_LOG_INFO;
static const char    *g_prefix = "uft";

void uft_log_init(const char *prefix)
{
    g_prefix = prefix;

    const char *env = getenv("UFT_LOG_LEVEL");
    if (env == NULL) return;
    if      (strcmp(env, "error") == 0) g_level = UFT_LOG_ERROR;
    else if (strcmp(env, "warn")  == 0) g_level = UFT_LOG_WARN;
    else if (strcmp(env, "info")  == 0) g_level = UFT_LOG_INFO;
    else if (strcmp(env, "debug") == 0) g_level = UFT_LOG_DEBUG;
}

void uft_log(uft_log_level level, const char *fmt, ...)
{
    static const char letter[] = { 'E', 'W', 'I', 'D' };
    char line[1024];

    if (level > g_level) return;

    int n = snprintf(line, sizeof line, "[%c] %s[%d] ",
                     letter[level], g_prefix, (int)getpid());
    if (n < 0) return;
    if ((size_t)n >= sizeof line) n = (int)sizeof line - 1;

    va_list ap;
    va_start(ap, fmt);
    int m = vsnprintf(line + n, sizeof line - (size_t)n, fmt, ap);
    va_end(ap);
    if (m < 0) return;

    size_t len = (size_t)n + (size_t)m;
    if (len > sizeof line - 2) len = sizeof line - 2;
    line[len++] = '\n';

    /*
     * One write() per line. Concurrent processes sharing this terminal then
     * interleave between lines instead of inside them: a write of at most
     * PIPE_BUF (4096) bytes to a pipe or terminal is atomic, and this buffer
     * is 1024.
     */
    ssize_t w = write(STDERR_FILENO, line, len);
    (void)w;   /* glibc marks write as warn_unused_result */
}

/**
 * Get the current time in milliseconds.
 * @return The current time in milliseconds.
 */
uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}
