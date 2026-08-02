#pragma once
/*
 * Host-test stub of esp_log.h.
 *
 * Logs go to stdout; TEST_QUIET silences them. The silenced form still
 * *compiles* the printf inside an `if (0)`, which matters for two reasons:
 *
 *  - The compiler type-checks every format string. A "%s" handed an int is a
 *    crash on device and is otherwise invisible here, because the ESP-IDF
 *    build is the only thing that ever sees these lines.
 *  - Variables used only in a log stay used, so -Wunused-variable means what
 *    it says instead of firing on every debug-only local.
 *
 * `if (0)` rather than `#define ... do {} while (0)`: the branch is folded
 * away at -O0 as dead code, so it costs nothing at runtime while keeping the
 * arguments in front of the compiler.
 */
#include <stdio.h>

#ifndef TEST_QUIET
#define ESP_LOG_PRINT(lvl, tag, fmt, ...) printf("[%s] %s: " fmt "\n", lvl, tag, ##__VA_ARGS__)
#else
#define ESP_LOG_PRINT(lvl, tag, fmt, ...)                          \
    do {                                                           \
        if (0) {                                                   \
            printf("[%s] %s: " fmt "\n", lvl, tag, ##__VA_ARGS__); \
        }                                                          \
    } while (0)
#endif

#define ESP_LOGE(tag, fmt, ...) ESP_LOG_PRINT("E", tag, fmt, ##__VA_ARGS__)
#define ESP_LOGW(tag, fmt, ...) ESP_LOG_PRINT("W", tag, fmt, ##__VA_ARGS__)
#define ESP_LOGI(tag, fmt, ...) ESP_LOG_PRINT("I", tag, fmt, ##__VA_ARGS__)

/* Debug and verbose are off in every real build too, but still compiled so
 * their format strings are checked. */
#define ESP_LOGD(tag, fmt, ...)                              \
    do {                                                     \
        if (0) {                                             \
            printf("[D] %s: " fmt "\n", tag, ##__VA_ARGS__); \
        }                                                    \
    } while (0)
#define ESP_LOGV(tag, fmt, ...)                              \
    do {                                                     \
        if (0) {                                             \
            printf("[V] %s: " fmt "\n", tag, ##__VA_ARGS__); \
        }                                                    \
    } while (0)
