// Test double: only what the plugin and the fake board touch.
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
typedef struct adsp2181 adsp2181_t;
adsp2181_t *adsp2181_create(void);
void adsp2181_destroy(adsp2181_t *cpu);
void adsp2181_coverage_gate(adsp2181_t *cpu, int on);
extern int fake_coverage_on;
#ifdef __cplusplus
}
#endif
