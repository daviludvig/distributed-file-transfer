#include "common/log.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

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

    if (level > g_level) return;

    /* The pid matters once the receiver forks: it is how you tell the
     * parent's lines from each child's. */
    fprintf(stderr, "[%c] %s[%d] ", letter[level], g_prefix, (int)getpid());

    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);

    fputc('\n', stderr);
}
