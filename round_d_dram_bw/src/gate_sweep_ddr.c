// gate_sweep_ddr.c - the Rx kernel of common/gate_sweep.c with the DRAM traffic of every target
// qubit, read from /dev/ddr_bw (SpacemiT ddraxi_mon).
//
// For every q: 1 warm-up (not measured) + <reps> gates. One DDR window covers all repetitions,
// because a single gate can take only 3-20 ms and the driver has jiffy resolution.
//
// Output columns (one row per q):
//   model_gbps         "effective" bandwidth computed by gate_sweep: 2*2^n*8 B / time
//   read_gbps          bytes the CPU master READ from DRAM / gate time (measured DRAM -> CPU)
//   write_gbps         bytes the CPU wrote to DRAM / gate time
//   ddrc_gbps          all reads and writes seen by the memory controller (whole system)
//   read_per_gate_mb   MB read from DRAM per gate (expected: vector size = 2^n*8 B)
//   read_ratio         read_per_gate / vector size (1.0 = every byte once; > 1 = extra traffic)
//
// Build: gcc -O3 -march=rv64gcv -fopenmp -Ibenchmark/src round_d_dram_bw/src/gate_sweep_ddr.c
//            -o bin/gate_sweep_ddr
// Run:   OMP_NUM_THREADS=1 ./bin/gate_sweep_ddr <n> <reps>
#include <stdlib.h>
#include <omp.h>
#include "ddr_monitor.h"

static int cmpd(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

int main(int argc, char **argv) {
    int n = argc > 1 ? atoi(argv[1]) : 24;
    int reps = argc > 2 ? atoi(argv[2]) : 5;
    size_t N = (size_t)1 << n;
    int T = omp_get_max_threads();
    double *tr = malloc(sizeof(double) * (reps > 0 ? reps : 1));

    float *psi = aligned_alloc(64, N * 2 * sizeof(float));
    if (!psi || !tr) {
        fprintf(stderr, "memory allocation failed\n");
        return 1;
    }
#pragma omp parallel for schedule(static)
    for (size_t i = 0; i < N; i++) {
        psi[2 * i] = 1e-3f;
        psi[2 * i + 1] = 0.0f;
    }

    if (ddrbw_open() < 0) return 2;
    fprintf(stderr, "n=%d qubits, %.1f MB, %d threads, %d repetitions\n", n, N * 8.0 / 1048576.0, T,
            reps);

    const float ur[4] = {0.8f, 0.0f, 0.0f, 0.8f};
    const float ui[4] = {0.0f, -0.6f, -0.6f, 0.0f};
    const double vec = N * 8.0;     // state vector in bytes
    const double model = 2.0 * vec; // traffic assumed by gate_sweep (read + write)

    printf("n,threads,qubit,stride_bytes,reps,time_ms_median,time_ms_min,model_gbps,read_gbps,"
           "write_gbps,"
           "total_gbps,ddrc_gbps,read_per_gate_mb,write_per_gate_mb,read_ratio,write_ratio,window_"
           "s,burst_bytes\n");

    for (int q = 0; q < n; q++) {
        size_t s = (size_t)1 << q;
        double tsum = 0;
        for (int r = -1; r < reps; r++) { // r = -1: warm-up
            if (r == 0) ddrbw_begin();
            double t0 = omp_get_wtime();
#pragma omp parallel
            {
#pragma omp for schedule(static) nowait
                for (size_t k = 0; k < N / 2; k++) {
                    size_t i = ((k >> q) << (q + 1)) | (k & (s - 1)); // bit q = 0
                    size_t j = i | s;                                 // bit q = 1
                    float ar = psi[2 * i], ai = psi[2 * i + 1];
                    float br = psi[2 * j], bi = psi[2 * j + 1];
                    psi[2 * i] = ur[0] * ar - ui[0] * ai + ur[1] * br - ui[1] * bi;
                    psi[2 * i + 1] = ur[0] * ai + ui[0] * ar + ur[1] * bi + ui[1] * br;
                    psi[2 * j] = ur[2] * ar - ui[2] * ai + ur[3] * br - ui[3] * bi;
                    psi[2 * j + 1] = ur[2] * ai + ui[2] * ar + ur[3] * bi + ui[3] * br;
                }
            }
            double t = omp_get_wtime() - t0;
            if (r >= 0) {
                tr[r] = t;
                tsum += t;
            }
        }
        ddrbw_win w = ddrbw_end();
        qsort(tr, reps, sizeof(double), cmpd);
        double med = tr[reps / 2];
        printf("%d,%d,%d,%zu,%d,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.2f,%.2f,%.3f,%.3f,%.3f,%d\n",
               n, T, q, s * 8, reps, med * 1e3, tr[0] * 1e3, model / med / 1e9,
               w.cpu_rd / tsum / 1e9, w.cpu_wr / tsum / 1e9, (w.cpu_rd + w.cpu_wr) / tsum / 1e9,
               w.ddr_bytes / tsum / 1e9, w.cpu_rd / reps / 1e6, w.cpu_wr / reps / 1e6,
               w.cpu_rd / reps / vec, w.cpu_wr / reps / vec, w.t_s, ddrbw_burst);
        fflush(stdout);
    }
    ddrbw_close();
    free(psi);
    free(tr);
    return 0;
}
