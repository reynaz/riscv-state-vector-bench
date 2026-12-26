// circsim.c - circuit simulator driven by a gate list (fp32 state vector, OpenMP).
//
// Gate lists come from round_b_circuit_sim/tools/gen_circuits.py, which documents the format.
// The kernel is the Rx loop of gate_sweep.c generalised to any 2x2 gate. Three kinds of gate:
//   MAT  : general 2x2 gate (H, X, RX, RY) with an optional control mask (CX)
//   DIAG : diagonal gate (RZ, P, CZ, CP, MCP). It needs no pairs: each amplitude is multiplied by
//          one number and the access is sequential for every target qubit
//   SWAP : exchanges two qubits
//
// Variants (selected at run time):
//   baseline : every gate is a full pass over the state vector, as in gate_sweep
//   -B b     : cache blocking. The state is split into chunks of 2^b amplitudes. Consecutive gates
//              with a target below b ("local" gates) run chunk by chunk: all of them finish while
//              the chunk is in L2. Diagonal gates and gates with a high control bit are local too.
//              A gate with a target >= b (global) runs as a full pass.
//   -R       : static qubit remapping. The logical qubits that are targeted most go to fast
//              physical positions; the slow positions (-S) are left to the least used qubits.
//   -T list  : prefetcher-aware sequential pre-read ("touch") for slow physical qubits, e.g. 7,8.
//              The X60 prefetcher does not recognise the pattern of gates on q=7-8 (two short
//              interleaved streams), so their data is waited for from DRAM. Reading the region
//              SEQUENTIALLY first brings it into the cache.
//                * Full pass of a MAT gate with a listed target: each thread splits its range into
//                  64 KB chunks, reads a chunk sequentially, then applies the gate to it.
//                * Blocked step: if the FIRST gate has a listed target, the chunk is read
//                  sequentially before its gates.
//              The pre-read never changes the result; -c verifies this.
//   -DSOA    : compile-time SoA layout (separate re[] and im[]). The default is AoS.
//
// Build (on the board):
//   gcc -O3 -march=rv64gcv -fopenmp round_b_circuit_sim/src/circsim.c -o bin/circsim_aos -lm
//   gcc -O3 -march=rv64gcv -fopenmp -DSOA round_b_circuit_sim/src/circsim.c -o bin/circsim_soa -lm
// Run:
//   cd round_b_circuit_sim
//   OMP_NUM_THREADS=4 ../bin/circsim_aos circuits/qft_n24.txt -r 3 -B 13 -R
//   ../bin/circsim_aos circuits/qft_n10.txt -c circuits/ref/qft_n10.ref -B 4   # correctness
// Options:
//   -r N     measured repetitions (default 3, plus one warm-up)
//   -B b     blocking with chunks of 2^b amplitudes (0 = off). 2^13 AoS = 64 KB
//   -R       remapping on
//   -S list  slow physical qubits, comma separated (default 5,6,7,8)
//   -T list  physical qubits whose gates get a sequential pre-read
//   -c ref   reference file (fp64 complex); the error is printed after the first run
//   -g file  time per step (CSV); a step is a full-pass gate or a local block
// stdout: one CSV row per repetition, header first.

#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include <complex.h>
#include <omp.h>

enum { G_MAT, G_DIAG, G_SWAP };
static const char *KINDNAME[] = {"mat", "diag", "swap"};

typedef struct {
    int kind;
    int t;          // MAT: target; DIAG: qubit selecting d0/d1 (-1 = none); SWAP: first qubit
    int t2;         // SWAP: second qubit
    uint64_t cmask; // MAT/DIAG: apply only where all of these bits are 1
    float m[8];     // MAT: u00 u01 u10 u11 (re,im). DIAG: d0 d1 (re,im)
    char name[8];
} gate_t;

typedef struct { // execution plan: a step is one full-pass gate or a block of local gates
    int g0, g1;  // gates [g0, g1)
    int blocked;
} step_t;

#ifdef SOA
static float *re_, *im_;
#define RE(i) re_[i]
#define IM(i) im_[i]
#define LAYOUT "soa"
#else
static float *psi;
#define RE(i) psi[2 * (i)]
#define IM(i) psi[2 * (i) + 1]
#define LAYOUT "aos"
#endif

// ---------------- kernels: unit range [u0, u1) ----------------
// MAT unit = amplitude pair (N/2 units), DIAG unit = amplitude (N), SWAP unit = 4 amplitudes (N/4)
static inline size_t ins0(size_t k, int q) { // insert a 0 at bit q of k
    return ((k >> q) << (q + 1)) | (k & (((size_t)1 << q) - 1));
}

static void k_mat(const gate_t *g, size_t u0, size_t u1) {
    const int q = g->t;
    const size_t s = (size_t)1 << q;
    const uint64_t cm = g->cmask;
    const float u0r = g->m[0], u0i = g->m[1], u1r = g->m[2], u1i = g->m[3];
    const float u2r = g->m[4], u2i = g->m[5], u3r = g->m[6], u3i = g->m[7];
    for (size_t k = u0; k < u1; k++) {
        size_t i = ((k >> q) << (q + 1)) | (k & (s - 1)); // bit q = 0
        if ((i & cm) != cm) continue;                     // control bits
        size_t j = i | s;                                 // bit q = 1
        float ar = RE(i), ai = IM(i), br = RE(j), bi = IM(j);
        RE(i) = u0r * ar - u0i * ai + u1r * br - u1i * bi;
        IM(i) = u0r * ai + u0i * ar + u1r * bi + u1i * br;
        RE(j) = u2r * ar - u2i * ai + u3r * br - u3i * bi;
        IM(j) = u2r * ai + u2i * ar + u3r * bi + u3i * br;
    }
}

static void k_diag(const gate_t *g, size_t u0, size_t u1) {
    const uint64_t cm = g->cmask;
    const int t = g->t;
    const float d0r = g->m[0], d0i = g->m[1], d1r = g->m[2], d1i = g->m[3];
    if (t < 0) {
        for (size_t i = u0; i < u1; i++) {
            if ((i & cm) != cm) continue;
            float ar = RE(i), ai = IM(i);
            RE(i) = d0r * ar - d0i * ai;
            IM(i) = d0r * ai + d0i * ar;
        }
    } else {
        for (size_t i = u0; i < u1; i++) {
            if ((i & cm) != cm) continue;
            int b = (i >> t) & 1;
            float dr = b ? d1r : d0r, di = b ? d1i : d0i;
            float ar = RE(i), ai = IM(i);
            RE(i) = dr * ar - di * ai;
            IM(i) = dr * ai + di * ar;
        }
    }
}

static void k_swap(const gate_t *g, size_t u0, size_t u1) {
    const int lo = g->t < g->t2 ? g->t : g->t2, hi = g->t < g->t2 ? g->t2 : g->t;
    const size_t sa = (size_t)1 << g->t, sb = (size_t)1 << g->t2;
    for (size_t k = u0; k < u1; k++) {
        size_t base = ins0(ins0(k, lo), hi);
        size_t x = base | sa, y = base | sb; // (a=1,b=0) <-> (a=0,b=1)
        float r = RE(x), m = IM(x);
        RE(x) = RE(y);
        IM(x) = IM(y);
        RE(y) = r;
        IM(y) = m;
    }
}

static const int UNIT_SHIFT[] = {1, 0, 2}; // log2 of the amplitudes per unit

static inline void apply_units(const gate_t *g, size_t u0, size_t u1) {
    switch (g->kind) {
    case G_MAT:
        k_mat(g, u0, u1);
        break;
    case G_DIAG:
        k_diag(g, u0, u1);
        break;
    default:
        k_swap(g, u0, u1);
        break;
    }
}

// ---------------- -T: sequential pre-read ----------------
static uint64_t TMASK = 0; // slow physical qubits (bit mask)
static volatile float touch_sink;
static inline void touch_amp(size_t a0, size_t a1) { // one access per line of amplitudes [a0,a1)
    float s = 0;
#ifdef SOA
    for (size_t a = a0; a < a1; a += 16)
        s += re_[a] + im_[a];
#else
    for (size_t a = a0; a < a1; a += 8)
        s += psi[2 * a];
#endif
    touch_sink += s;
}
static inline int needs_touch(const gate_t *g) {
    if (!TMASK) return 0;
    if (g->kind == G_MAT) return (int)(TMASK >> g->t & 1);
    if (g->kind == G_SWAP) return (int)((TMASK >> g->t & 1) | (TMASK >> g->t2 & 1));
    return 0;
}
#define TOUCH_PAIRS ((size_t)1 << 12) // 4096 pairs = 8192 amplitudes = 64 KB (AoS)
// Full pass of a MAT gate on the pairs [u0,u1), in 64 KB chunks: read first, then apply
static void k_mat_touch(const gate_t *g, size_t u0, size_t u1) {
    const int q = g->t;
    const size_t s = (size_t)1 << q;
    size_t P = TOUCH_PAIRS < s ? s : TOUCH_PAIRS; // at least one 2^q block per chunk
    for (size_t p = u0; p < u1;) {
        size_t pe = (p / P + 1) * P;
        if (pe > u1) pe = u1;
        size_t lo = ins0(p, q) & ~((s << 1) - 1); // start of the block, aligned to 2^(q+1)
        size_t hi = (ins0(pe - 1, q) | s) + 1;
        touch_amp(lo, hi);
        k_mat(g, p, pe);
        p = pe;
    }
}

// ---------------- gate list reader ----------------
static void setm(gate_t *g, double complex a, double complex b, double complex c,
                 double complex d) {
    double complex v[4] = {a, b, c, d};
    for (int x = 0; x < 4; x++) {
        g->m[2 * x] = (float)creal(v[x]);
        g->m[2 * x + 1] = (float)cimag(v[x]);
    }
}

static gate_t *read_gates(const char *path, int *n_out, int *ng_out) {
    FILE *f = fopen(path, "r");
    if (!f) {
        perror(path);
        exit(1);
    }
    int n = -1, ng = 0, cap = 1024;
    gate_t *gs = malloc(cap * sizeof *gs);
    char line[8192];
    int ln = 0;
    while (fgets(line, sizeof line, f)) {
        ln++;
        char *tok[256];
        int nt = 0;
        for (char *p = strtok(line, " \t\r\n"); p && nt < 256; p = strtok(NULL, " \t\r\n"))
            tok[nt++] = p;
        if (nt == 0 || tok[0][0] == '#') continue;
        if (!strcmp(tok[0], "QUBITS")) {
            n = atoi(tok[1]);
            continue;
        }
        if (n < 0) {
            fprintf(stderr, "%s: missing QUBITS line\n", path);
            exit(1);
        }
        if (ng == cap) {
            cap *= 2;
            gs = realloc(gs, cap * sizeof *gs);
        }
        gate_t *g = &gs[ng++];
        memset(g, 0, sizeof *g);
        snprintf(g->name, sizeof g->name, "%s", tok[0]);
        const char *G = tok[0];
        int q0 = nt > 1 ? atoi(tok[1]) : 0, q1 = nt > 2 ? atoi(tok[2]) : 0;
        double th;
        const double r2 = 1.0 / sqrt(2.0);
        if (!strcmp(G, "H")) {
            g->kind = G_MAT;
            g->t = q0;
            setm(g, r2, r2, r2, -r2);
        } else if (!strcmp(G, "X")) {
            g->kind = G_MAT;
            g->t = q0;
            setm(g, 0, 1, 1, 0);
        } else if (!strcmp(G, "Y")) {
            g->kind = G_MAT;
            g->t = q0;
            setm(g, 0, -I, I, 0);
        } else if (!strcmp(G, "RX")) {
            th = atof(tok[2]);
            g->kind = G_MAT;
            g->t = q0;
            setm(g, cos(th / 2), -I * sin(th / 2), -I * sin(th / 2), cos(th / 2));
        } else if (!strcmp(G, "RY")) {
            th = atof(tok[2]);
            g->kind = G_MAT;
            g->t = q0;
            setm(g, cos(th / 2), -sin(th / 2), sin(th / 2), cos(th / 2));
        } else if (!strcmp(G, "CX")) {
            g->kind = G_MAT;
            g->t = q1;
            g->cmask = 1ull << q0;
            setm(g, 0, 1, 1, 0);
        } else if (!strcmp(G, "RZ")) {
            th = atof(tok[2]);
            g->kind = G_DIAG;
            g->t = q0;
            setm(g, cexp(-I * th / 2), cexp(I * th / 2), 0, 0);
        } else if (!strcmp(G, "Z") || !strcmp(G, "P") || !strcmp(G, "S") || !strcmp(G, "T")) {
            th = !strcmp(G, "Z")   ? M_PI
                 : !strcmp(G, "S") ? M_PI / 2
                 : !strcmp(G, "T") ? M_PI / 4
                                   : atof(tok[2]);
            g->kind = G_DIAG;
            g->t = -1;
            g->cmask = 1ull << q0;
            setm(g, cexp(I * th), 0, 0, 0);
        } else if (!strcmp(G, "CZ") || !strcmp(G, "CP")) {
            th = !strcmp(G, "CZ") ? M_PI : atof(tok[3]);
            g->kind = G_DIAG;
            g->t = -1;
            g->cmask = (1ull << q0) | (1ull << q1);
            setm(g, cexp(I * th), 0, 0, 0);
        } else if (!strcmp(G, "MCP")) { // MCP q0 q1 ... qk theta
            th = atof(tok[nt - 1]);
            g->kind = G_DIAG;
            g->t = -1;
            for (int x = 1; x < nt - 1; x++)
                g->cmask |= 1ull << atoi(tok[x]);
            setm(g, cexp(I * th), 0, 0, 0);
        } else if (!strcmp(G, "SWAP")) {
            g->kind = G_SWAP;
            g->t = q0;
            g->t2 = q1;
        } else {
            fprintf(stderr, "%s:%d: unknown gate %s\n", path, ln, G);
            exit(1);
        }
    }
    fclose(f);
    *n_out = n;
    *ng_out = ng;
    return gs;
}

// ---------------- remapping ----------------
// perm[logical] = physical. Fast positions come first and slow ones last; the logical qubit that is
// targeted most gets the fastest position.
static void make_perm(const gate_t *gs, int ng, int n, const char *slow, int *perm) {
    int cnt[64] = {0}, isslow[64] = {0}, order[64], pref[64], np = 0;
    for (int x = 0; x < ng; x++) {
        if (gs[x].kind == G_MAT)
            cnt[gs[x].t]++;
        else if (gs[x].kind == G_SWAP) {
            cnt[gs[x].t]++;
            cnt[gs[x].t2]++;
        }
    }
    char buf[256];
    snprintf(buf, sizeof buf, "%s", slow);
    for (char *p = strtok(buf, ","); p; p = strtok(NULL, ",")) {
        int q = atoi(p);
        if (q >= 0 && q < n) isslow[q] = 1;
    }
    for (int q = 0; q < n; q++)
        if (!isslow[q]) pref[np++] = q;
    for (int q = 0; q < n; q++)
        if (isslow[q]) pref[np++] = q;
    for (int q = 0; q < n; q++)
        order[q] = q;
    for (int a = 1; a < n; a++) { // stable sort, most used first
        int v = order[a], b = a - 1;
        while (b >= 0 && cnt[order[b]] < cnt[v]) {
            order[b + 1] = order[b];
            b--;
        }
        order[b + 1] = v;
    }
    for (int r = 0; r < n; r++)
        perm[order[r]] = pref[r];
}

static uint64_t map_mask(uint64_t m, const int *perm, int n) {
    uint64_t o = 0;
    for (int q = 0; q < n; q++)
        if (m >> q & 1) o |= 1ull << perm[q];
    return o;
}

static void apply_perm(gate_t *gs, int ng, const int *perm, int n) {
    for (int x = 0; x < ng; x++) {
        gate_t *g = &gs[x];
        g->cmask = map_mask(g->cmask, perm, n);
        if (g->t >= 0) g->t = perm[g->t];
        if (g->kind == G_SWAP) g->t2 = perm[g->t2];
    }
}

// ---------------- plan ----------------
static int is_local(const gate_t *g, int b) {
    if (g->kind == G_DIAG) return 1;
    if (g->kind == G_MAT) return g->t < b;
    return g->t < b && g->t2 < b;
}

static step_t *make_plan(const gate_t *gs, int ng, int b, int *ns_out) {
    step_t *st = malloc((ng + 1) * sizeof *st);
    int ns = 0;
    for (int x = 0; x < ng;) {
        if (b > 0 && is_local(&gs[x], b)) {
            int y = x;
            while (y < ng && is_local(&gs[y], b))
                y++;
            st[ns++] = (step_t){x, y, 1};
            x = y;
        } else {
            st[ns++] = (step_t){x, x + 1, 0};
            x++;
        }
    }
    *ns_out = ns;
    return st;
}

// ---------------- execution ----------------
static void init_state(size_t N) {
#pragma omp parallel for schedule(static)
    for (size_t i = 0; i < N; i++) {
        RE(i) = 0.0f;
        IM(i) = 0.0f;
    }
    RE(0) = 1.0f;
}

static void run(const gate_t *gs, const step_t *st, int ns, int n, int b, double *tstep) {
    const size_t N = (size_t)1 << n;
    const size_t C = b > 0 ? (size_t)1 << b : N;
    const size_t nch = N / C;
#pragma omp parallel
    {
        const int T = omp_get_num_threads(), tid = omp_get_thread_num();
        for (int s = 0; s < ns; s++) {
            if (!st[s].blocked) {
                const gate_t *g = &gs[st[s].g0];
                size_t U = N >> UNIT_SHIFT[g->kind];
                if (g->kind == G_MAT && needs_touch(g))
                    k_mat_touch(g, U * tid / T, U * (tid + 1) / T);
                else
                    apply_units(g, U * tid / T,
                                U * (tid + 1) / T); // same split as schedule(static)
            } else {
#pragma omp for schedule(static) nowait
                for (size_t c = 0; c < nch; c++) {
                    if (needs_touch(&gs[st[s].g0])) touch_amp(c * C, (c + 1) * C);
                    for (int x = st[s].g0; x < st[s].g1; x++) {
                        const gate_t *g = &gs[x];
                        int sh = UNIT_SHIFT[g->kind];
                        apply_units(g, (c * C) >> sh, ((c + 1) * C) >> sh);
                    }
                }
            }
#pragma omp barrier
            if (tstep) {
#pragma omp master
                tstep[s] = omp_get_wtime();
            }
        }
    }
}

static void check_ref(const char *path, int n, const int *perm) {
    size_t N = (size_t)1 << n;
    FILE *f = fopen(path, "rb");
    if (!f) {
        perror(path);
        return;
    }
    double *ref = malloc(N * 2 * sizeof(double));
    if (fread(ref, sizeof(double), 2 * N, f) != 2 * N) {
        fprintf(stderr, "reference file too short: %s\n", path);
        fclose(f);
        free(ref);
        return;
    }
    fclose(f);
    double maxerr = 0, nrm = 0, ovr = 0, ovi = 0;
    for (size_t i = 0; i < N; i++) {
        size_t p = 0; // logical index -> physical index
        for (int q = 0; q < n; q++)
            if (i >> q & 1) p |= (size_t)1 << perm[q];
        double ar = RE(p), ai = IM(p), rr = ref[2 * i], ri = ref[2 * i + 1];
        double e = hypot(ar - rr, ai - ri);
        if (e > maxerr) maxerr = e;
        nrm += ar * ar + ai * ai;
        ovr += rr * ar + ri * ai;
        ovi += rr * ai - ri * ar; // <ref|psi>
    }
    double fid = ovr * ovr + ovi * ovi;
    fprintf(stderr, "ACCURACY %s: max_error=%.3e  norm=%.7f  fidelity=%.7f  %s\n", path, maxerr,
            nrm, fid, (maxerr < 1e-4 && fabs(fid - 1) < 1e-4) ? "OK" : "FAILED");
    free(ref);
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr,
                "usage: %s circuit.txt [-r N] [-B b] [-R] [-S 5,6,7,8] [-c ref] [-g steps.csv] [-T "
                "7,8]\n",
                argv[0]);
        return 1;
    }
    const char *path = argv[1], *ref = NULL, *slow = "5,6,7,8", *gpath = NULL;
    int reps = 3, b = 0, remap = 0;
    for (int a = 2; a < argc; a++) {
        if (!strcmp(argv[a], "-r") && a + 1 < argc)
            reps = atoi(argv[++a]);
        else if (!strcmp(argv[a], "-B") && a + 1 < argc)
            b = atoi(argv[++a]);
        else if (!strcmp(argv[a], "-R"))
            remap = 1;
        else if (!strcmp(argv[a], "-S") && a + 1 < argc)
            slow = argv[++a];
        else if (!strcmp(argv[a], "-c") && a + 1 < argc)
            ref = argv[++a];
        else if (!strcmp(argv[a], "-g") && a + 1 < argc)
            gpath = argv[++a];
        else if (!strcmp(argv[a], "-T") && a + 1 < argc) {
            char tb[256];
            snprintf(tb, sizeof tb, "%s", argv[++a]);
            for (char *p = strtok(tb, ","); p; p = strtok(NULL, ","))
                TMASK |= 1ull << atoi(p);
        } else {
            fprintf(stderr, "unknown option %s\n", argv[a]);
            return 1;
        }
    }
    int n, ng;
    gate_t *gs = read_gates(path, &n, &ng);
    if (n < 2 || n > 34) {
        fprintf(stderr, "n=%d is not supported\n", n);
        return 1;
    }
    if (b >= n) b = 0; // blocking is pointless if a chunk holds the whole state
    if (b > 0 && b < 3) {
        fprintf(stderr, "-B must be at least 3 (SWAP works on units of 4)\n");
        return 1;
    }

    int perm[64];
    for (int q = 0; q < n; q++)
        perm[q] = q;
    if (remap) {
        make_perm(gs, ng, n, slow, perm);
        apply_perm(gs, ng, perm, n);
    }

    int ns;
    step_t *st = make_plan(gs, ng, b, &ns);
    int nloc = 0, nblk = 0;
    for (int s = 0; s < ns; s++)
        if (st[s].blocked) {
            nblk++;
            nloc += st[s].g1 - st[s].g0;
        }

    int ntouch = 0;
    for (int s = 0; s < ns; s++)
        if (needs_touch(&gs[st[s].g0])) ntouch++;
    fprintf(stderr, "-T mask 0x%llx: %d steps with pre-read\n", (unsigned long long)TMASK, ntouch);
    size_t N = (size_t)1 << n;
#ifdef SOA
    re_ = aligned_alloc(64, N * sizeof(float));
    im_ = aligned_alloc(64, N * sizeof(float));
    if (!re_ || !im_) {
        fprintf(stderr, "memory allocation failed\n");
        return 1;
    }
#else
    psi = aligned_alloc(64, N * 2 * sizeof(float));
    if (!psi) {
        fprintf(stderr, "memory allocation failed\n");
        return 1;
    }
#endif
    const char *cname = strrchr(path, '/') ? strrchr(path, '/') + 1 : path;
    int T = omp_get_max_threads();
    fprintf(stderr,
            "%s: n=%d, %d gates, %d steps (%d local blocks holding %d gates, %d full passes), "
            "%s, %d threads, B=%d (chunk %.1f KB), remap=%d\n",
            cname, n, ng, ns, nblk, nloc, ns - nblk, LAYOUT, T, b,
            b ? (double)((size_t)1 << b) * 8 / 1024 : 0.0, remap);
    if (remap) {
        fprintf(stderr, "perm (logical->physical):");
        for (int q = 0; q < n; q++)
            fprintf(stderr, " %d->%d", q, perm[q]);
        fprintf(stderr, "\n");
    }

    double *tstep = gpath ? malloc(ns * sizeof(double)) : NULL;
    FILE *gf = NULL;
    if (gpath) {
        gf = fopen(gpath, "w");
        if (!gf) {
            perror(gpath);
            return 1;
        }
        fprintf(
            gf,
            "rep,step,blocked,gate_count,first_gate,kind,target,target2,control_mask,time_ms\n");
    }

    printf("circuit,n,layout,threads,block_bits,remap,gates,steps,full_passes,rep,time_ms,ms_per_"
           "gate,touch_mask,touch_steps\n");
    for (int r = -1; r < reps; r++) { // r = -1: warm-up
        init_state(N);
        double t0 = omp_get_wtime();
        run(gs, st, ns, n, b, tstep);
        double t = omp_get_wtime() - t0;
        if (r == -1 && ref) check_ref(ref, n, perm);
        if (r < 0) continue;
        printf("%s,%d,%s,%d,%d,%d,%d,%d,%d,%d,%.3f,%.4f,0x%llx,%d\n", cname, n, LAYOUT, T, b, remap,
               ng, ns, ns - nblk, r, t * 1e3, t * 1e3 / ng, (unsigned long long)TMASK, ntouch);
        fflush(stdout);
        if (gf) {
            double prev = t0;
            for (int s = 0; s < ns; s++) {
                const gate_t *g = &gs[st[s].g0];
                fprintf(gf, "%d,%d,%d,%d,%s,%s,%d,%d,0x%llx,%.4f\n", r, s, st[s].blocked,
                        st[s].g1 - st[s].g0, g->name, KINDNAME[g->kind], g->t,
                        g->kind == G_SWAP ? g->t2 : -1, (unsigned long long)g->cmask,
                        (tstep[s] - prev) * 1e3);
                prev = tstep[s];
            }
        }
    }
    if (gf) fclose(gf);
    return 0;
}
