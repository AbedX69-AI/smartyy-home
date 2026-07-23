#pragma once
/* Host-test stub of esp_log.h — logs go to stdout (silence with TEST_QUIET). */
#include <stdio.h>

#ifndef TEST_QUIET
#define ESP_LOG_IMPL(lvl, tag, fmt, ...) \
    printf("[%s] %s: " fmt "\n", lvl, tag, ##__VA_ARGS__)
#else
#define ESP_LOG_IMPL(lvl, tag, fmt, ...) do {} while (0)
#endif

#define ESP_LOGE(tag, fmt, ...) ESP_LOG_IMPL("E", tag, fmt, ##__VA_ARGS__)
#define ESP_LOGW(tag, fmt, ...) ESP_LOG_IMPL("W", tag, fmt, ##__VA_ARGS__)
#define ESP_LOGI(tag, fmt, ...) ESP_LOG_IMPL("I", tag, fmt, ##__VA_ARGS__)
#define ESP_LOGD(tag, fmt, ...) do {} while (0)
#define ESP_LOGV(tag, fmt, ...) do {} while (0)
