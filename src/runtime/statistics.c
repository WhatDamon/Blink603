#include "runtime/statistics.h"
#include "platform/plat.h"

#include <inttypes.h>
#include <stdio.h>

/* The machine can restart or resume between calls. Accumulate only the
 * counters and host time belonging to each run. */
void run_statistics_collect(run_statistics *stats, machine *m, uint64_t budget)
{
    const uint64_t prior[2] = {m->cpu.insn_count, m->cpu1.insn_count};
    const uint64_t idle = m->cpu.idle_insns + m->cpu1.idle_insns;
    const uint64_t faults = m->cpu1_illegal;
    const uint64_t start = plat_ticks_ns();
    const uint64_t clocks = machine_run(m, budget);
    stats->host_ns += plat_ticks_ns() - start;
    stats->clocks += clocks;
    stats->emulated_seconds += (double)clocks / m->clock_hz;
    stats->instructions[0] += m->cpu.insn_count - prior[0];
    stats->instructions[1] += m->cpu1.insn_count - prior[1];
    stats->idle += m->cpu.idle_insns + m->cpu1.idle_insns - idle;
    stats->faults += m->cpu1_illegal - faults;
}

void run_statistics_print(const run_statistics *stats, int cpu1_running, int json)
{
    const uint64_t total = stats->instructions[0] + stats->instructions[1];
    const uint64_t active = total > stats->idle ? total - stats->idle : 0;
    const double host_s = (double)stats->host_ns / 1e9;
    const double speed = host_s > 0.0 ? stats->emulated_seconds / host_s : 0.0;
    if (json) {
        printf("{\"clocks\":%" PRIu64 ",\"cpu0\":%" PRIu64 ",\"cpu1\":%" PRIu64
               ",\"idle\":%" PRIu64 ",\"active\":%" PRIu64 ",\"cpu1_faults\":%" PRIu64
               ",\"host_ms\":%.3f,\"speed_ratio\":%.6f}\n",
               stats->clocks, stats->instructions[0], stats->instructions[1], stats->idle,
               active, stats->faults, host_s * 1000, speed);
        return;
    }
    printf("bebox: ran %" PRIu64 " clocks in %.2f emulated s\n", stats->clocks, stats->emulated_seconds);
    printf("cpus: cpu1=%s illegal=%" PRIu64 ", instructions cpu0=%" PRIu64 " cpu1=%" PRIu64
           " idle=%" PRIu64 " active=%" PRIu64 "\n", cpu1_running ? "running" : "stopped",
           stats->faults, stats->instructions[0], stats->instructions[1], stats->idle, active);
    printf("cpus: %.0f M instructions outside the idle loop, %.1f M/s of host time (%.2fx)\n",
           (double)active / 1e6, host_s > 0.0 ? (double)active / 1e6 / host_s : 0.0, speed);
}
