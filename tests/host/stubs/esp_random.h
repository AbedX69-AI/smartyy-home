#pragma once
/* Host-test stub of esp_random.h. Deterministic PRNG - see esp_stubs.c. */
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
uint32_t esp_random(void);
void test_random_seed(uint32_t seed);
#ifdef __cplusplus
}
#endif
