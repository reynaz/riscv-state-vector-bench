// pmu_scan.c - scans the raw PMU event codes of the X60 and takes a "fingerprint" of each code
// under known workloads, which helps to guess what it counts.
// Goal: find the L2 miss event (and memory traffic, if any), which Linux does not expose under a
// generic name. Root is not needed (perf_event_paranoid=2, user space only).
//
// Four workloads run for every code and the counts are printed:
//   L1  : pointer chase over 16 KB    (data in L1)
//   L2  : pointer chase over 256 KB   (data in L2, not in L1)
//   RAM : pointer chase over 64 MB    (data in DRAM)
//   SEQ : sequential read of 64 MB    (1 M cache lines; the prefetcher is active)
// The chases perform NL loads (default 2^20).
//
// Expected fingerprints (approximate):
//   L1 miss        : L1~0,  L2~NL, RAM~NL
//   L2 access      : L1~0,  L2~NL, RAM~NL   (may equal L1 miss)
//   L2 miss/refill : L1~0,  L2~0,  RAM~NL,  SEQ~1M (if prefetches are included)
//   memory read    : L1~0,  L2~0,  RAM~NL,  SEQ~1M
//   loads          : L1~NL, L2~NL, RAM~NL
//
// Build (on the board): gcc -O2 round_a_diagnostics/src/pmu_scan.c -o bin/pmu_scan
// Run:                  ./bin/pmu_scan [first_code] [last_code] [extra_code_hex ...]
//                       default 0x00..0xff
// stdout CSV:           code,status,L1,L2,RAM,SEQ  (status: ok or the errno text)

#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <errno.h>
#include <unistd.h>
#include <sched.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <linux/perf_event.h>

#define LINE 64
typedef struct node {
    struct node *next;
    char pad[LINE - sizeof(void *)];
} node_t;
static long long NL = 1 << 20;
static volatile uintptr_t sink;
static volatile float fsink;

static uint64_t rs = 0x9E3779B97F4A7C15ULL;
static uint64_t rnd(void) {
    rs ^= rs << 13;
    rs ^= rs >> 7;
    rs ^= rs << 17;
    return rs;
}

static node_t *make_chain(size_t bytes) {
    size_t n = bytes / LINE;
    node_t *b = aligned_alloc(4096, n * LINE);
    memset(b, 0, n * LINE);
    size_t *o = malloc(n * sizeof *o);
    for (size_t i = 0; i < n; i++)
        o[i] = i;
    for (size_t i = n - 1; i > 0; i--) {
        size_t j = rnd() % (i + 1);
        size_t t = o[i];
        o[i] = o[j];
        o[j] = t;
    }
    for (size_t i = 0; i < n; i++)
        b[o[i]].next = &b[o[(i + 1) % n]];
    free(o);
    return b;
}
static node_t *chase(node_t *p, long long n) {
    for (long long i = 0; i < n; i += 4) {
        p = p->next;
        p = p->next;
        p = p->next;
        p = p->next;
    }
    return p;
}

static node_t *chain_l1, *chain_l2, *chain_ram;
static float *seqbuf;
static size_t seqn;

static void run(int w) {
    switch (w) {
    case 0:
        sink = (uintptr_t)chase(chain_l1, NL);
        break;
    case 1:
        sink = (uintptr_t)chase(chain_l2, NL);
        break;
    case 2:
        sink = (uintptr_t)chase(chain_ram, NL);
        break;
    case 3: {
        float s = 0;
        for (size_t i = 0; i < seqn; i += 16)
            s += seqbuf[i];
        fsink = s;
    } break;
    }
}

static int open_ev(unsigned type, unsigned long long cfg) {
    struct perf_event_attr a;
    memset(&a, 0, sizeof a);
    a.size = sizeof a;
    a.type = type;
    a.config = cfg;
    a.disabled = 1;
    a.exclude_kernel = 1;
    a.exclude_hv = 1;
    return (int)syscall(SYS_perf_event_open, &a, 0, -1, -1, 0);
}
static long long measure(int fd, int w) {
    long long v = -1;
    run(w); // warm-up (settles the cache state)
    ioctl(fd, PERF_EVENT_IOC_RESET, 0);
    ioctl(fd, PERF_EVENT_IOC_ENABLE, 0);
    run(w);
    ioctl(fd, PERF_EVENT_IOC_DISABLE, 0);
    if (read(fd, &v, sizeof v) != sizeof v) v = -1;
    return v;
}
static void row(const char *label, unsigned type, unsigned long long cfg) {
    int fd = open_ev(type, cfg);
    if (fd < 0) {
        printf("%s,%s,,,,\n", label, strerror(errno));
        fflush(stdout);
        return;
    }
    long long v[4];
    for (int w = 0; w < 4; w++)
        v[w] = measure(fd, w);
    close(fd);
    printf("%s,ok,%lld,%lld,%lld,%lld\n", label, v[0], v[1], v[2], v[3]);
    fflush(stdout);
}

int main(int argc, char **argv) {
    unsigned long long lo = argc > 1 ? strtoull(argv[1], 0, 0) : 0x00;
    unsigned long long hi = argc > 2 ? strtoull(argv[2], 0, 0) : 0xff;
    cpu_set_t s;
    CPU_ZERO(&s);
    CPU_SET(0, &s);
    sched_setaffinity(0, sizeof s, &s);

    chain_l1 = make_chain(16 << 10);
    chain_l2 = make_chain(256 << 10);
    chain_ram = make_chain(64 << 20);
    seqn = (64 << 20) / sizeof(float);
    seqbuf = aligned_alloc(4096, seqn * sizeof(float));
    for (size_t i = 0; i < seqn; i++)
        seqbuf[i] = 1e-6f;

    fprintf(stderr, "pmu_scan: NL=%lld loads/chase, SEQ=%zu lines, codes 0x%llx..0x%llx\n", NL,
            seqn / 16, lo, hi);
    printf("code,status,L1,L2,RAM,SEQ\n");
    // Reference: events that Linux opens under generic names (calibration)
    row("ref_cycles", PERF_TYPE_HARDWARE, PERF_COUNT_HW_CPU_CYCLES);
    row("ref_instr", PERF_TYPE_HARDWARE, PERF_COUNT_HW_INSTRUCTIONS);
    row("ref_l1d_rd_acc", PERF_TYPE_HW_CACHE,
        PERF_COUNT_HW_CACHE_L1D | (PERF_COUNT_HW_CACHE_OP_READ << 8) |
            (PERF_COUNT_HW_CACHE_RESULT_ACCESS << 16));
    row("ref_l1d_rd_miss", PERF_TYPE_HW_CACHE,
        PERF_COUNT_HW_CACHE_L1D | (PERF_COUNT_HW_CACHE_OP_READ << 8) |
            (PERF_COUNT_HW_CACHE_RESULT_MISS << 16));
    row("ref_dtlb_rd_miss", PERF_TYPE_HW_CACHE,
        PERF_COUNT_HW_CACHE_DTLB | (PERF_COUNT_HW_CACHE_OP_READ << 8) |
            (PERF_COUNT_HW_CACHE_RESULT_MISS << 16));

    char label[32];
    for (unsigned long long c = lo; c <= hi; c++) {
        snprintf(label, sizeof label, "0x%llx", c);
        row(label, PERF_TYPE_RAW, c);
    }
    for (int i = 3; i < argc; i++) { // extra codes, for example from the device tree
        unsigned long long c = strtoull(argv[i], 0, 0);
        snprintf(label, sizeof label, "0x%llx", c);
        row(label, PERF_TYPE_RAW, c);
    }
    return 0;
}
