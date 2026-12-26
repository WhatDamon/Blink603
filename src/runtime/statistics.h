#ifndef BEBOX_RUNTIME_STATISTICS_H
#define BEBOX_RUNTIME_STATISTICS_H

#include "core/machine.h"

typedef struct {
    uint64_t clocks, instructions[2], idle, faults, host_ns;
    double emulated_seconds;
} run_statistics;

void run_statistics_print(const run_statistics *stats, int cpu1_running, int json);
void run_statistics_collect(run_statistics *stats, machine *m, uint64_t budget);

#endif
