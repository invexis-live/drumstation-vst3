#include "adsp2181_core.h"
#include <stdlib.h>
struct adsp2181 { int unused; };
int fake_coverage_on = 1;
adsp2181_t *adsp2181_create(void) { return calloc(1, sizeof(struct adsp2181)); }
void adsp2181_destroy(adsp2181_t *cpu) { free(cpu); }
void adsp2181_coverage_gate(adsp2181_t *cpu, int on) { (void)cpu; fake_coverage_on = on; }
