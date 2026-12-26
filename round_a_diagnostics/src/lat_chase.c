// lat_chase.c - memory latency by pointer chasing (L1 / L2 / DRAM) and a test for separate L2s.
//
// Idea: every cache line holds the address of the next one, in random order. Each load depends on
// the previous one, so misses cannot overlap, and the random order gives the prefetcher no
// pattern. Time / number of loads = pure latency. The buffer size decides which level holds it.
//
// Modes:
//   -m full : all lines in random order (a step can also miss in the TLB)
//   -m page : 4 KB pages in random order, the 64 lines of each page in random order
//             (one TLB miss per ~64 loads; use it for the DRAM latency)
// One CPU  (-c 0)   : size sweep with one thread.
// Two CPUs (-c 0,4) : two threads AT THE SAME TIME, each chasing in its own buffer. If the total
//             working set does not fit in one L2 (512 KB), latency must rise on the same cluster
//             (0,1) but not on different clusters (0,4).
//
// Build (on the board): gcc -O2 -pthread round_a_diagnostics/src/lat_chase.c -o bin/lat_chase
// Examples:             ./bin/lat_chase -m page -s 4 -S 262144 -c 0
//                       ./bin/lat_chase -m page -s 128 -S 1024 -c 0,4
// stdout CSV:           mode,cpus,thread,cpu,size_kb,loads,ns_per_load

#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <sched.h>
#include <pthread.h>
#include <time.h>

#define LINE 64
typedef struct node {
    struct node *next;
    char pad[LINE - sizeof(void *)];
} node_t;

static int mode_page = 1;
static long long min_kb = 4, max_kb = 262144;
static long long loads_min = 1 << 21; // minimum number of loads per measurement
static int reps = 3;                  // repetitions per size, the median is reported

static uint64_t rng_state = 88172645463325252ULL;
static uint64_t rnd(void) { // xorshift64
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 7;
    rng_state ^= rng_state << 17;
    return rng_state;
}
static void shuffle(size_t *a, size_t n) {
    for (size_t i = n - 1; i > 0; i--) {
        size_t j = rnd() % (i + 1);
        size_t t = a[i];
        a[i] = a[j];
        a[j] = t;
    }
}
static double now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}
static void pin(int cpu) {
    cpu_set_t s;
    CPU_ZERO(&s);
    CPU_SET(cpu, &s);
    if (sched_setaffinity(0, sizeof s, &s) != 0) perror("sched_setaffinity");
}

// Build a closed chain of nlines lines (the last line points to the first)
static void build_chain(node_t *buf, size_t nlines) {
    size_t *ord = malloc(nlines * sizeof *ord);
    if (!mode_page || nlines < 64) {
        for (size_t i = 0; i < nlines; i++)
            ord[i] = i;
        shuffle(ord, nlines);
    } else {
        size_t npages = nlines / 64, k = 0;
        size_t *pg = malloc(npages * sizeof *pg), ln[64];
        for (size_t p = 0; p < npages; p++)
            pg[p] = p;
        shuffle(pg, npages);
        for (size_t p = 0; p < npages; p++) {
            for (int l = 0; l < 64; l++)
                ln[l] = l;
            shuffle(ln, 64);
            for (int l = 0; l < 64; l++)
                ord[k++] = pg[p] * 64 + ln[l];
        }
        free(pg);
    }
    for (size_t i = 0; i < nlines; i++)
        buf[ord[i]].next = &buf[ord[(i + 1) % nlines]];
    free(ord);
}

static node_t *chase(node_t *p, long long n) {
    for (long long i = 0; i < n; i += 8) {
        p = p->next;
        p = p->next;
        p = p->next;
        p = p->next;
        p = p->next;
        p = p->next;
        p = p->next;
        p = p->next;
    }
    return p;
}

static int cmpd(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

// ---- two-thread mode ----
typedef struct {
    int cpu, tid;
    size_t bytes;
    double ns;
    pthread_barrier_t *bar;
} targ_t;
static volatile uintptr_t sink;

static void *worker(void *v) {
    targ_t *a = v;
    pin(a->cpu);
    size_t nlines = a->bytes / LINE;
    node_t *buf = aligned_alloc(4096, nlines * LINE); // first touch by this thread
    memset(buf, 0, nlines * LINE);
    build_chain(buf, nlines);
    long long n = loads_min > (long long)nlines ? loads_min : (long long)nlines;
    double r[16];
    for (int k = 0; k < reps; k++) {
        node_t *p = chase(buf, nlines); // warm-up: one pass over the chain
        pthread_barrier_wait(a->bar);   // both threads start together
        double t0 = now();
        p = chase(p, n);
        r[k] = (now() - t0) * 1e9 / n;
        sink = (uintptr_t)p;
        pthread_barrier_wait(a->bar);
    }
    qsort(r, reps, sizeof r[0], cmpd);
    a->ns = r[reps / 2];
    free(buf);
    return NULL;
}

int main(int argc, char **argv) {
    int cpus[2] = {0, -1}, ncpu = 1, opt;
    char cpustr[32] = "0";
    while ((opt = getopt(argc, argv, "m:s:S:c:n:r:")) != -1) {
        switch (opt) {
        case 'm':
            mode_page = strcmp(optarg, "full") != 0;
            break;
        case 's':
            min_kb = atoll(optarg);
            break;
        case 'S':
            max_kb = atoll(optarg);
            break;
        case 'n':
            loads_min = atoll(optarg);
            break;
        case 'r':
            reps = atoi(optarg);
            if (reps < 1) reps = 1;
            if (reps > 15) reps = 15;
            break;
        case 'c':
            snprintf(cpustr, sizeof cpustr, "%s", optarg);
            ncpu = sscanf(optarg, "%d,%d", &cpus[0], &cpus[1]);
            break;
        default:
            fprintf(stderr,
                    "usage: %s [-m full|page] [-s minKB] [-S maxKB] [-c cpu[,cpu]] [-n loads] [-r "
                    "reps]\n",
                    argv[0]);
            return 1;
        }
    }
    for (char *c = cpustr; *c; c++)
        if (*c == ',') *c = '|';
    fprintf(stderr, "lat_chase: mode=%s, %lld..%lld KB, cpu=%s, reps=%d\n",
            mode_page ? "page" : "full", min_kb, max_kb, cpustr, reps);
    printf("mode,cpus,thread,cpu,size_kb,loads,ns_per_load\n");

    // sizes: 2^k and 1.5 * 2^k, to see the steps more clearly
    for (long long kb = min_kb; kb <= max_kb; kb *= 2) {
        long long sizes[2] = {kb, kb + kb / 2};
        for (int z = 0; z < 2; z++) {
            long long skb = sizes[z];
            if (skb > max_kb || (z == 1 && kb / 2 == 0)) continue;
            size_t bytes = (size_t)skb * 1024;
            if (ncpu == 1) {
                pin(cpus[0]);
                size_t nlines = bytes / LINE;
                node_t *buf = aligned_alloc(4096, nlines * LINE);
                if (!buf) {
                    fprintf(stderr, "out of memory\n");
                    return 1;
                }
                memset(buf, 0, nlines * LINE);
                build_chain(buf, nlines);
                long long n = loads_min > (long long)nlines ? loads_min : (long long)nlines;
                double r[16];
                node_t *p = chase(buf, nlines);
                for (int k = 0; k < reps; k++) {
                    double t0 = now();
                    p = chase(p, n);
                    r[k] = (now() - t0) * 1e9 / n;
                }
                sink = (uintptr_t)p;
                qsort(r, reps, sizeof r[0], cmpd);
                printf("%s,%s,0,%d,%lld,%lld,%.2f\n", mode_page ? "page" : "full", cpustr, cpus[0],
                       skb, n, r[reps / 2]);
                free(buf);
            } else {
                pthread_barrier_t bar;
                pthread_barrier_init(&bar, NULL, 2);
                pthread_t th[2];
                targ_t a[2];
                for (int t = 0; t < 2; t++) {
                    a[t] = (targ_t){.cpu = cpus[t], .tid = t, .bytes = bytes, .bar = &bar};
                    pthread_create(&th[t], NULL, worker, &a[t]);
                }
                for (int t = 0; t < 2; t++)
                    pthread_join(th[t], NULL);
                pthread_barrier_destroy(&bar);
                long long n =
                    loads_min > (long long)(bytes / LINE) ? loads_min : (long long)(bytes / LINE);
                for (int t = 0; t < 2; t++)
                    printf("%s,%s,%d,%d,%lld,%lld,%.2f\n", mode_page ? "page" : "full", cpustr, t,
                           cpus[t], skb, n, a[t].ns);
            }
            fflush(stdout);
        }
    }
    return 0;
}
