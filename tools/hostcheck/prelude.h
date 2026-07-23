/* Host-check prelude: newlib symbols missing from glibc */
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
void __assert_func(const char*, int, const char*, const char*) __attribute__((noreturn));
#ifdef __cplusplus
}
#endif
/* lwip guards its struct iovec behind #if !defined(iovec); glibc already provides it */
#include <sys/uio.h>
#define iovec iovec
