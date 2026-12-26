// pmu.h - user-space hardware counters through perf_event_open (the perf tool is not needed).
//
// With perf_event_paranoid=2 a process may read its OWN counters in user mode only
// (exclude_kernel=1).
//
// Events:
//   cycles, instructions   generic Linux events
//   l1d_miss               PERF_TYPE_HW_CACHE: L1D read miss
//   dtlb_miss              PERF_TYPE_HW_CACHE: dTLB read miss
//   raw events             PF_RAW environment variable, comma separated
//                          (default "0xa3,0xb9,0xac"). Their meaning is INFERRED from
//                          measurements, not documented by the vendor:
//                          0xa3 = page table walk, 0xb9 = L2 miss, 0xac = L2 access
//
// Events are opened one by one, not as a group. If the core has too few counters the kernel
// multiplexes them; values are then scaled by time_enabled/time_running and 'mux' is set.
#ifndef PMU_H
#define PMU_H
#define _GNU_SOURCE
#include <linux/perf_event.h>
#include <sys/syscall.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#define PMU_MAX 10

typedef struct {
    int n;
    int fd[PMU_MAX];
    char name[PMU_MAX][24];
    double val[PMU_MAX]; // result of the last pmu_stop() (scaled)
    int mux;             // 1 = at least one event was multiplexed
} pmu_t;

static int pmu_open1(uint32_t type, uint64_t config) {
    struct perf_event_attr a;
    memset(&a, 0, sizeof a);
    a.size = sizeof a;
    a.type = type;
    a.config = config;
    a.disabled = 1;
    a.exclude_kernel = 1;
    a.exclude_hv = 1;
    a.read_format = PERF_FORMAT_TOTAL_TIME_ENABLED | PERF_FORMAT_TOTAL_TIME_RUNNING;
    return (int)syscall(SYS_perf_event_open, &a, 0, -1, -1, 0);
}

static void pmu_add(pmu_t *p, const char *nm, uint32_t type, uint64_t cfg) {
    if (p->n >= PMU_MAX) return;
    int fd = pmu_open1(type, cfg);
    if (fd < 0) {
        fprintf(stderr, "[pmu] cannot open %s (skipped)\n", nm);
        return;
    }
    p->fd[p->n] = fd;
    snprintf(p->name[p->n], sizeof p->name[0], "%s", nm);
    p->n++;
}

// PMU_OFF=1 opens no counters (control run without counters)
static void pmu_init(pmu_t *p) {
    memset(p, 0, sizeof *p);
    const char *off = getenv("PMU_OFF");
    if (off && atoi(off)) return;
    pmu_add(p, "cycles", PERF_TYPE_HARDWARE, PERF_COUNT_HW_CPU_CYCLES);
    pmu_add(p, "instr", PERF_TYPE_HARDWARE, PERF_COUNT_HW_INSTRUCTIONS);
    pmu_add(p, "l1d_miss", PERF_TYPE_HW_CACHE,
            PERF_COUNT_HW_CACHE_L1D | (PERF_COUNT_HW_CACHE_OP_READ << 8) |
                (PERF_COUNT_HW_CACHE_RESULT_MISS << 16));
    pmu_add(p, "dtlb_miss", PERF_TYPE_HW_CACHE,
            PERF_COUNT_HW_CACHE_DTLB | (PERF_COUNT_HW_CACHE_OP_READ << 8) |
                (PERF_COUNT_HW_CACHE_RESULT_MISS << 16));
    const char *raw = getenv("PF_RAW");
    char buf[256];
    snprintf(buf, sizeof buf, "%s", raw ? raw : "0xa3,0xb9,0xac");
    for (char *t = strtok(buf, ","); t; t = strtok(NULL, ",")) {
        char nm[24];
        snprintf(nm, sizeof nm, "raw_%s", t[0] == '0' && t[1] == 'x' ? t + 2 : t);
        pmu_add(p, nm, PERF_TYPE_RAW, strtoull(t, NULL, 0));
    }
}

static void pmu_start(pmu_t *p) {
    for (int i = 0; i < p->n; i++) {
        ioctl(p->fd[i], PERF_EVENT_IOC_RESET, 0);
    }
    for (int i = 0; i < p->n; i++) {
        ioctl(p->fd[i], PERF_EVENT_IOC_ENABLE, 0);
    }
}

static void pmu_stop(pmu_t *p) {
    for (int i = 0; i < p->n; i++)
        ioctl(p->fd[i], PERF_EVENT_IOC_DISABLE, 0);
    p->mux = 0;
    for (int i = 0; i < p->n; i++) {
        uint64_t r[3] = {0, 0, 0};
        if (read(p->fd[i], r, sizeof r) != (ssize_t)sizeof r) {
            p->val[i] = -1;
            continue;
        }
        if (r[2] && r[2] < r[1]) {
            p->val[i] = (double)r[0] * r[1] / r[2];
            p->mux = 1;
        } else
            p->val[i] = (double)r[0];
    }
}

// Part of the CSV header: ",cycles_per,instr_per,l1d_miss_per,..." (per = per unit)
static void pmu_header(const pmu_t *p, FILE *f) {
    for (int i = 0; i < p->n; i++)
        fprintf(f, ",%s_per", p->name[i]);
    fprintf(f, ",mux");
}
static void pmu_row(const pmu_t *p, FILE *f, double units) {
    for (int i = 0; i < p->n; i++)
        fprintf(f, ",%.4f", p->val[i] < 0 ? -1.0 : p->val[i] / units);
    fprintf(f, ",%d", p->mux);
}
#endif
