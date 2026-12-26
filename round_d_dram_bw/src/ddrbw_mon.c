// ddrbw_mon.c - measures DRAM traffic with /dev/ddr_bw.
//
// Modes:
//   ddrbw_mon probe            port/master table (check that the CPU row is where it should be)
//   ddrbw_mon calib [MiB]      known traffic: READ a buffer 4 times, then WRITE it 4 times and
//                              compare the counter with the expected values
//   ddrbw_mon idle <seconds>   background traffic of the idle system
//   ddrbw_mon run <command...> runs a command, samples every 200 ms, prints a time series + total
//                              (stdout of the command goes to stderr)
//
// Build: gcc -O2 -Ibenchmark/src round_d_dram_bw/src/ddrbw_mon.c -o bin/ddrbw_mon
#define _GNU_SOURCE
#include <stdlib.h>
#include <signal.h>
#include <sys/wait.h>
#include "ddr_monitor.h"

static void print_ports(void) {
    printf("# idx,name,port_id,mid,rd_MB,wr_MB\n");
    for (int i = 0; i < DDRBW_NMON; i++)
        printf("# %d,%.9s,%u,%u,%.1f,%.1f\n", i, ddrbw_mon[i].name, ddrbw_mon[i].port_id,
               ddrbw_mon[i].mid, 16e-6 * ddrbw_mon[i].rd_bytes, 16e-6 * ddrbw_mon[i].wr_bytes);
}

static void row(const char *tag, ddrbw_win w, double exp_rd, double exp_wr) {
    printf("%s,%.3f,%.1f,%.1f,%.1f,%.1f,%.1f,%.3f,%.3f,%.3f,%.1f,%.1f,%d\n", tag, w.t_s,
           w.ddr_bytes / 1e6, w.cpu_rd / 1e6, w.cpu_wr / 1e6, w.all_rd / 1e6, w.all_wr / 1e6,
           w.ddr_bytes / w.t_s / 1e9, w.cpu_rd / w.t_s / 1e9, (w.cpu_rd + w.cpu_wr) / w.t_s / 1e9,
           exp_rd / 1e6, exp_wr / 1e6, ddrbw_burst);
    fflush(stdout);
}
#define HDR                                                                                        \
    "tag,window_s,ddrc_mb,cpu_read_mb,cpu_write_mb,all_read_mb,all_write_mb,ddrc_gbps,cpu_read_"   \
    "gbps,cpu_total_gbps,expected_read_mb,expected_write_mb,burst_bytes\n"

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s probe|calib [MiB]|idle <s>|run <command...>\n", argv[0]);
        return 1;
    }
    if (ddrbw_open() < 0) return 2;

    if (!strcmp(argv[1], "probe")) {
        ddrbw_begin();
        usleep(300000);
        ddrbw_win w = ddrbw_end();
        printf(HDR);
        row("probe_idle", w, 0, 0);
        print_ports();
    } else if (!strcmp(argv[1], "calib")) {
        size_t mib = argc > 2 ? (size_t)atol(argv[2]) : 256;
        size_t n = mib * 1048576 / 8;
        uint64_t *buf = aligned_alloc(64, n * 8);
        if (!buf) {
            fprintf(stderr, "out of memory\n");
            return 1;
        }
        for (size_t i = 0; i < n; i++)
            buf[i] = i; // map the pages first
        printf(HDR);
        volatile uint64_t sink = 0;
        const int P = 4;
        ddrbw_begin();
        for (int p = 0; p < P; p++) {
            uint64_t s = 0;
            for (size_t i = 0; i < n; i++)
                s += buf[i];
            sink += s;
        }
        ddrbw_win w = ddrbw_end();
        row("calib_read", w, (double)P * n * 8, 0);
        print_ports();
        ddrbw_begin();
        for (int p = 0; p < P; p++)
            for (size_t i = 0; i < n; i++)
                buf[i] = i ^ (uint64_t)p ^ sink;
        w = ddrbw_end();
        row("calib_write", w, (double)P * n * 8 /* write-allocate reads */, (double)P * n * 8);
        ddrbw_begin();
        for (int p = 0; p < P; p++)
            for (size_t i = 0; i < n; i++)
                buf[i] += 1; // read + write
        w = ddrbw_end();
        row("calib_rmw", w, (double)P * n * 8, (double)P * n * 8);
        free(buf);
    } else if (!strcmp(argv[1], "idle")) {
        double s = argc > 2 ? atof(argv[2]) : 2;
        printf(HDR);
        ddrbw_begin();
        usleep((useconds_t)(s * 1e6));
        row("idle", ddrbw_end(), 0, 0);
    } else if (!strcmp(argv[1], "run") && argc > 2) {
        printf(HDR);
        ddrbw_begin();
        pid_t pid = fork();
        if (pid == 0) {
            dup2(2, 1);
            execvp(argv[2], argv + 2);
            perror("exec");
            _exit(127);
        }
        ddrbw_win tot;
        memset(&tot, 0, sizeof tot);
        int st = 0, k = 0;
        char tag[32];
        for (;;) {
            usleep(190000); // ddrbw_end adds ~10 ms -> ~200 ms per sample
            pid_t r = waitpid(pid, &st, WNOHANG);
            ddrbw_win w = ddrbw_end();
            snprintf(tag, sizeof tag, "t%04d", k++);
            row(tag, w, 0, 0);
            tot.t_s += w.t_s;
            tot.ddr_bytes += w.ddr_bytes;
            tot.cmd += w.cmd;
            tot.cpu_rd += w.cpu_rd;
            tot.cpu_wr += w.cpu_wr;
            tot.all_rd += w.all_rd;
            tot.all_wr += w.all_wr;
            if (r == pid) break;
        }
        row("TOTAL", tot, 0, 0);
        ddrbw_close();
        return WIFEXITED(st) ? WEXITSTATUS(st) : 1;
    } else {
        fprintf(stderr, "unknown mode\n");
        return 1;
    }
    ddrbw_close();
    return 0;
}
