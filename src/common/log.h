#ifndef UFT_LOG_H
#define UFT_LOG_H

#include <time.h>
#include <stdint.h>

typedef enum {
    UFT_LOG_ERROR = 0,
    UFT_LOG_WARN,
    UFT_LOG_INFO,
    UFT_LOG_DEBUG
} uft_log_level;

/* Sets the process prefix and reads UFT_LOG_LEVEL (error|warn|info|debug). */
void uft_log_init(const char *prefix);
void uft_log(uft_log_level level, const char *fmt, ...)
     __attribute__((format(printf, 2, 3)));

#define LOG_ERROR(...) uft_log(UFT_LOG_ERROR, __VA_ARGS__)
#define LOG_WARN(...)  uft_log(UFT_LOG_WARN,  __VA_ARGS__)
#define LOG_INFO(...)  uft_log(UFT_LOG_INFO,  __VA_ARGS__)
#define LOG_DEBUG(...) uft_log(UFT_LOG_DEBUG, __VA_ARGS__)

uint64_t now_ms(void);

#endif /* UFT_LOG_H */
