// gs_sim.c - gate_sweep driver for simulators (QEMU cache plugin, gem5).
// The GATE LOOP is the one in common/gate_sweep.c, reduced to a single q, one thread and one
// application. To isolate the cost of the gate, run with q < 0 (initialisation only) and subtract
// that result.
//
// Cross build: riscv64-linux-gnu-gcc-14 -O3 -march=rv64gcv -static gs_sim.c -o bin/gs_sim
// Run:         ./gs_sim <n> <q>      (q = -1: initialisation only)
//              ./gs_sim <n> <q> 2    (warm-up + measured = 2 applications)
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv) {
    int n = argc > 1 ? atoi(argv[1]) : 20;
    int q = argc > 2 ? atoi(argv[2]) : 0;
    int apps = argc > 3 ? atoi(argv[3]) : 1;
    size_t N = (size_t)1 << n;
    float *psi = aligned_alloc(64, N * 2 * sizeof(float));
    if (!psi) return 1;
    for (size_t i = 0; i < N; i++) {
        psi[2 * i] = 1e-3f;
        psi[2 * i + 1] = 0.0f;
    }

    const float ur[4] = {0.8f, 0.0f, 0.0f, 0.8f};
    const float ui[4] = {0.0f, -0.6f, -0.6f, 0.0f};
    if (q >= 0) {
        size_t s = (size_t)1 << q;
        for (int a = 0; a < apps; a++) {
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
    }
    double sum = 0; // keeps the compiler from dropping the loop
    for (size_t i = 0; i < N; i += 4096)
        sum += psi[2 * i];
    printf("n=%d q=%d apps=%d check=%g\n", n, q, apps, sum);
    free(psi);
    return 0;
}
