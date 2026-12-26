// pf_probe.c - microbenchmarks that identify the TYPE of the X60 hardware prefetcher.
//
// Idea: run access patterns that must be SLOW on a core without a prefetcher. If a pattern runs
// fast with few L1D misses, there is a prefetcher that recognises it. The X60 is in-order, so it
// stalls as soon as a loaded value is used: without a prefetcher every new cache line costs about
// one DRAM latency (~172 ns, see round_a_diagnostics/src/lat_chase.c), with one a few ns.
//
// Tests (single thread, pinned to one core, buffer much larger than L2):
//   stride    : one stream with a constant step of S bytes (8..16384, also negative). The largest
//               S that stays fast is the largest stride the prefetcher follows. Fast only for
//               S <= 64 (128): "next-line"; fast for larger S: "stride" prefetcher. For S >= 4096
//               every access is on a new page, which shows whether page boundaries are crossed.
//   runs      : one stream, read R bytes, skip R bytes (the pattern of each stream of a gate).
//               Misses per line = the warm-up cost of the prefetcher in every run.
//   pair      : the exact access pattern of gate_sweep (pairs i and i+2^q), q=3..13, read only
//               (ro) and read-write (rw). No arithmetic, only the memory pattern.
//   streams   : K independent sequential streams, round-robin (K=1..32). How many streams can
//               the prefetcher follow at once?
//   chunks    : chunks of C bytes in random order, sequential inside (C=512..64K). Misses per
//               chunk = training length; 4K against 8K shows the effect of page boundaries.
//   chase     : dependent pointer chasing: consecutive lines (seq64), 256 B steps (str256) and
//               random (rand). No prefetcher can help with rand (control case).
//   gather    : independent random loads (4 accumulators). Faster than chase rand means that the
//               core can overlap misses (memory-level parallelism).
//
// Build (on the board; no vectorisation, so that every access is one scalar load):
//   gcc -O2 -march=rv64gc -fno-tree-vectorize round_e_prefetcher/src/pf_probe.c -o bin/pf_probe
// Run:
//   ./bin/pf_probe [test|all] [-m MB] [-r reps] [-c core] [-H]
//     -m  buffer size in MB (default 256)     -r  repetitions (default 3, the median is reported)
//     -c  core (default 0)                    -H  ask for transparent huge pages (default 4 KiB)
//   Environment: PF_RAW="0xa3,0xb9,0xac" (raw PMU events), PMU_OFF=1 (control without counters)
// stdout CSV: test,p1,p2,accesses,lines,time_ms,ns_per_access,ns_per_line,
//             l1d_miss_per_line,<event>_per (per access),mux
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <sched.h>
#include <sys/mman.h>
#include "pmu.h"

#define LINE 64
static char *buf; // measured buffer
static size_t BUF;
static char *flushbuf; // used to flush the caches (8 MB > 512 KB L2)
#define FLUSH_BYTES (8u << 20)
static int REPS = 3;
static pmu_t P;
static volatile uint64_t sink;
static const size_t MAXACC = 4u << 20; // at most ~4M accesses per test

static double now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec * 1e-9;
}
static uint64_t rng = 88172645463325252ull;
static inline uint64_t xr(void) {
    rng ^= rng << 13;
    rng ^= rng >> 7;
    rng ^= rng << 17;
    return rng;
}

static void flush_caches(void) { // fill L1 and L2 with other data
    uint64_t s = 0;
    for (size_t i = 0; i < FLUSH_BYTES; i += LINE) {
        flushbuf[i] += 1;
        s += flushbuf[i + 8];
    }
    sink += s;
}

typedef uint64_t (*kfn)(void *);

// Measure one case REPS times and print the repetition with the median time.
static void run_case(const char *test, const char *p1, long p2, kfn f, void *ctx, double acc,
                     double lines) {
    double t[16], v[16][PMU_MAX];
    int mux[16];
    int R = REPS > 16 ? 16 : REPS;
    for (int r = 0; r < R; r++) {
        flush_caches();
        pmu_start(&P);
        double t0 = now();
        sink += f(ctx);
        t[r] = now() - t0;
        pmu_stop(&P);
        memcpy(v[r], P.val, sizeof P.val);
        mux[r] = P.mux;
    }
    int idx[16];
    for (int r = 0; r < R; r++)
        idx[r] = r;
    for (int a = 0; a < R; a++)
        for (int b = a + 1; b < R; b++)
            if (t[idx[b]] < t[idx[a]]) {
                int x = idx[a];
                idx[a] = idx[b];
                idx[b] = x;
            }
    int m = idx[R / 2];
    memcpy(P.val, v[m], sizeof P.val);
    P.mux = mux[m];
    double l1 = -1;
    for (int i = 0; i < P.n; i++)
        if (!strcmp(P.name[i], "l1d_miss")) l1 = P.val[i];
    printf("%s,%s,%ld,%.0f,%.0f,%.3f,%.3f,%.3f,%.4f", test, p1, p2, acc, lines, t[m] * 1e3,
           t[m] * 1e9 / acc, t[m] * 1e9 / lines, l1 < 0 ? -1.0 : l1 / lines);
    pmu_row(&P, stdout, acc);
    printf("\n");
    fflush(stdout);
}

// ---------------- 1) stride ----------------
typedef struct {
    long S;
    size_t n;
} stride_ctx;
static uint64_t k_stride(void *c_) {
    stride_ctx *c = c_;
    char *p = c->S > 0 ? buf : buf + BUF - 8;
    uint64_t s = 0;
    for (size_t i = 0; i < c->n; i++) {
        s += *(uint64_t *)p;
        p += c->S;
    }
    return s;
}
static void t_stride(void) {
    long Ss[] = {8,    16,   32,   64,   128,  192,  256,   320, 384, 512,  768,
                 1024, 1536, 2048, 3072, 4096, 8192, 16384, -8,  -64, -256, -1024};
    for (unsigned k = 0; k < sizeof Ss / sizeof Ss[0]; k++) {
        long S = Ss[k], a = S < 0 ? -S : S;
        stride_ctx c = {S, BUF / a};
        if (c.n > MAXACC) c.n = MAXACC;
        double lines = a >= LINE ? c.n : (double)c.n * a / LINE;
        char p1[24];
        snprintf(p1, sizeof p1, "%ld", S);
        run_case("stride", p1, 0, k_stride, &c, c.n, lines);
    }
}

// ---------------- 2) runs: read R, skip R ----------------
typedef struct {
    size_t R, nblk;
} runs_ctx;
static uint64_t k_runs(void *c_) {
    runs_ctx *c = c_;
    uint64_t s = 0;
    char *p = buf;
    for (size_t b = 0; b < c->nblk; b++, p += 2 * c->R)
        for (size_t o = 0; o < c->R; o += 8)
            s += *(uint64_t *)(p + o);
    return s;
}
static void t_runs(void) {
    size_t Rs[] = {128, 256, 512, 1024, 2048, 4096, 8192, 16384, 65536};
    for (unsigned k = 0; k < sizeof Rs / sizeof Rs[0]; k++) {
        runs_ctx c = {Rs[k], BUF / (2 * Rs[k])};
        size_t acc = c.nblk * (c.R / 8);
        if (acc > MAXACC) {
            c.nblk = MAXACC / (c.R / 8);
            acc = c.nblk * (c.R / 8);
        }
        char p1[24];
        snprintf(p1, sizeof p1, "%zu", c.R);
        run_case("runs", p1, (long)c.R, k_runs, &c, acc, (double)c.nblk * c.R / LINE);
    }
}

// ---------------- 3) pair: the exact pattern of gate_sweep ----------------
typedef struct {
    int q, rw;
    size_t npairs;
} pair_ctx;
static uint64_t k_pair(void *c_) {
    pair_ctx *c = c_;
    uint64_t *a = (uint64_t *)buf, s = 0, st = (uint64_t)1 << c->q;
    for (size_t k = 0; k < c->npairs; k++) {
        size_t i = ((k >> c->q) << (c->q + 1)) | (k & (st - 1));
        size_t j = i | st;
        uint64_t x = a[i], y = a[j];
        if (c->rw) {
            a[i] = x + y;
            a[j] = x - y;
        } else
            s += x ^ y;
    }
    return s;
}
static void t_pair(void) {
    for (int rw = 0; rw < 2; rw++)
        for (int q = 3; q <= 13; q++) {
            pair_ctx c = {q, rw, BUF / 16};
            if (c.npairs > MAXACC / 2) c.npairs = MAXACC / 2;
            c.npairs &= ~(((size_t)1 << q) - 1);
            run_case("pair", rw ? "rw" : "ro", q, k_pair, &c, 2.0 * c.npairs,
                     2.0 * c.npairs * 8 / LINE);
        }
}

// ---------------- 4) streams: K concurrent sequential streams ----------------
typedef struct {
    int K;
    size_t per;
    char *p[64];
} streams_ctx;
static uint64_t k_streams(void *c_) {
    streams_ctx *c = c_;
    uint64_t s = 0;
    for (size_t o = 0; o < c->per * 8; o += 8)
        for (int k = 0; k < c->K; k++)
            s += *(uint64_t *)(c->p[k] + o);
    return s;
}
static void t_streams(void) {
    int Ks[] = {1, 2, 3, 4, 6, 8, 12, 16, 24, 32};
    for (unsigned z = 0; z < sizeof Ks / sizeof Ks[0]; z++) {
        streams_ctx c;
        c.K = Ks[z];
        size_t region = BUF / c.K;
        // different 4 KB offset + line shift per stream, so they do not share a cache set
        for (int k = 0; k < c.K; k++)
            c.p[k] = buf + k * region + (size_t)k * (4096 + 320);
        c.per = (region - 64 * (4096 + 320)) / 8; // largest offset + margin
        if (c.per * c.K > MAXACC) c.per = MAXACC / c.K;
        double acc = (double)c.per * c.K;
        char p1[24];
        snprintf(p1, sizeof p1, "%d", c.K);
        run_case("streams", p1, c.K, k_streams, &c, acc, acc * 8 / LINE);
    }
}

// ---------------- 5) chunks in random order ----------------
typedef struct {
    size_t C, n;
    uint32_t *ord;
} chunks_ctx;
static uint64_t k_chunks(void *c_) {
    chunks_ctx *c = c_;
    uint64_t s = 0;
    for (size_t b = 0; b < c->n; b++) {
        char *p = buf + (size_t)c->ord[b] * c->C;
        for (size_t o = 0; o < c->C; o += 8)
            s += *(uint64_t *)(p + o);
    }
    return s;
}
static void t_chunks(void) {
    size_t Cs[] = {512, 1024, 2048, 4096, 8192, 16384, 65536};
    for (unsigned z = 0; z < sizeof Cs / sizeof Cs[0]; z++) {
        chunks_ctx c;
        c.C = Cs[z];
        size_t tot = BUF / c.C;
        c.n = MAXACC / (c.C / 8);
        if (c.n > tot) c.n = tot;
        uint32_t *all = malloc(tot * sizeof *all);
        for (size_t i = 0; i < tot; i++)
            all[i] = (uint32_t)i;
        for (size_t i = tot - 1; i > 0; i--) {
            size_t j = xr() % (i + 1);
            uint32_t x = all[i];
            all[i] = all[j];
            all[j] = x;
        }
        c.ord = all;
        char p1[24];
        snprintf(p1, sizeof p1, "%zu", c.C);
        // p2 = number of chunks; l1d_miss_per_line * (C/64) = misses per chunk
        run_case("chunks", p1, (long)c.n, k_chunks, &c, (double)c.n * c.C / 8,
                 (double)c.n * c.C / LINE);
        free(all);
    }
}

// ---------------- 6) chase: dependent loads ----------------
typedef struct {
    size_t steps;
} chase_ctx;
static uint64_t k_chase(void *c_) {
    chase_ctx *c = c_;
    void **p = (void **)buf;
    for (size_t i = 0; i < c->steps; i++)
        p = (void **)*p;
    return (uint64_t)(uintptr_t)p;
}
static void t_chase(void) {
    size_t nl = BUF / LINE;
    chase_ctx c;
    c.steps = nl < (1u << 20) ? nl - 1 : (1u << 20);
    // seq64: line i -> line i+1
    for (size_t i = 0; i + 1 < nl; i++)
        *(void **)(buf + i * LINE) = buf + (i + 1) * LINE;
    *(void **)(buf + (nl - 1) * LINE) = buf;
    run_case("chase", "seq64", 64, k_chase, &c, c.steps, c.steps);
    // str256: steps of 256 B
    size_t n4 = BUF / 256;
    for (size_t i = 0; i < n4; i++)
        *(void **)(buf + i * 256) = buf + ((i + 1) % n4) * 256;
    chase_ctx c2 = {c.steps < n4 - 1 ? c.steps : n4 - 1};
    run_case("chase", "str256", 256, k_chase, &c2, c2.steps, c2.steps);
    // rand: random permutation of all lines with a single cycle (Sattolo)
    uint32_t *perm = malloc(nl * sizeof *perm);
    for (size_t i = 0; i < nl; i++)
        perm[i] = (uint32_t)i;
    for (size_t i = nl - 1; i > 0; i--) {
        size_t j = xr() % i;
        uint32_t x = perm[i];
        perm[i] = perm[j];
        perm[j] = x;
    }
    for (size_t i = 0; i < nl; i++)
        *(void **)(buf + (size_t)i * LINE) = buf + (size_t)perm[i] * LINE;
    free(perm);
    run_case("chase", "rand", 0, k_chase, &c, c.steps, c.steps);
}

// ---------------- 7) gather: independent random loads ----------------
typedef struct {
    size_t n;
    uint32_t *idx;
} gather_ctx;
static uint64_t k_gather(void *c_) {
    gather_ctx *c = c_;
    uint64_t s0 = 0, s1 = 0, s2 = 0, s3 = 0;
    for (size_t i = 0; i + 3 < c->n; i += 4) {
        s0 += *(uint64_t *)(buf + (size_t)c->idx[i] * LINE);
        s1 += *(uint64_t *)(buf + (size_t)c->idx[i + 1] * LINE);
        s2 += *(uint64_t *)(buf + (size_t)c->idx[i + 2] * LINE);
        s3 += *(uint64_t *)(buf + (size_t)c->idx[i + 3] * LINE);
    }
    return s0 + s1 + s2 + s3;
}
static void t_gather(void) {
    gather_ctx c;
    c.n = 1u << 20;
    c.idx = malloc(c.n * sizeof *c.idx);
    size_t nl = BUF / LINE;
    for (size_t i = 0; i < c.n; i++)
        c.idx[i] = (uint32_t)(xr() % nl);
    run_case("gather", "rand4", 4, k_gather, &c, c.n, c.n);
    free(c.idx);
}

int main(int argc, char **argv) {
    const char *which = "all";
    size_t mb = 256;
    int core = 0, huge = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-m") && i + 1 < argc)
            mb = strtoul(argv[++i], 0, 0);
        else if (!strcmp(argv[i], "-r") && i + 1 < argc)
            REPS = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-c") && i + 1 < argc)
            core = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-H"))
            huge = 1;
        else
            which = argv[i];
    }
    cpu_set_t cs;
    CPU_ZERO(&cs);
    CPU_SET(core, &cs);
    if (sched_setaffinity(0, sizeof cs, &cs)) perror("sched_setaffinity");
    BUF = mb << 20;
    buf = mmap(0, BUF, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    flushbuf = mmap(0, FLUSH_BYTES, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (buf == MAP_FAILED || flushbuf == MAP_FAILED) {
        perror("mmap");
        return 1;
    }
    madvise(buf, BUF, huge ? MADV_HUGEPAGE : MADV_NOHUGEPAGE);
    for (size_t i = 0; i < BUF; i += 8)
        *(uint64_t *)(buf + i) = i; // create the pages
    memset(flushbuf, 1, FLUSH_BYTES);
    pmu_init(&P);
    fprintf(stderr, "pf_probe: %zu MB buffer, core %d, %s pages, %d repetitions, %d counters\n", mb,
            core, huge ? "THP" : "4KB", REPS, P.n);
    printf("test,p1,p2,accesses,lines,time_ms,ns_per_access,ns_per_line,l1d_miss_per_line");
    pmu_header(&P, stdout);
    printf("\n");
    int all = !strcmp(which, "all");
    if (all || !strcmp(which, "stride")) t_stride();
    if (all || !strcmp(which, "runs")) t_runs();
    if (all || !strcmp(which, "pair")) t_pair();
    if (all || !strcmp(which, "streams")) t_streams();
    if (all || !strcmp(which, "chunks")) t_chunks();
    if (all || !strcmp(which, "gather")) t_gather();
    if (all || !strcmp(which, "chase")) t_chase(); // overwrites the buffer, so it runs last
    return 0;
}
