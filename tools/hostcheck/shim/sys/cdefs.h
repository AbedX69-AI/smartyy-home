#pragma once
#include_next <sys/cdefs.h>
/* newlib (device libc) defines __containerof; host glibc does not */
#ifndef __containerof
#include <stddef.h>
#define __containerof(ptr, type, member) ((type *)((char *)(ptr) - offsetof(type, member)))
#endif
