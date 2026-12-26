# Round D: measured DRAM bandwidth

`gate_sweep` derives an effective bandwidth from the run time, assuming that every byte is read and
written once. This round measures the traffic at the memory controller instead.

The K1 has no DDR PMU in perf. The SpacemiT driver `spacemit-ddraxi-mon` provides two independent
counters through `/dev/ddr_bw`:

1. **AXI port monitor, master = CPU:** bytes that the CPU clusters read from and write to DRAM. Display
   and GPU are other masters and do not count.
2. **DRAM controller command counter:** all reads and writes of the system.

`benchmark/src/ddr_monitor.h` wraps this interface. A lock file prevents two programs of this
repository from opening the device at the same time.

```bash
bash round_d_dram_bw/scripts/run_round_d.sh        # on the board, ~5-8 min
```

If only root can read the device, the script asks once for `sudo chmod a+r /dev/ddr_bw`, which lasts
until the next reboot.

> **Warning:** do not open `/dev/ddr_bw` by hand (for example with `cat`). The driver can crash the
> board.

**Check first:** in `calib_*.csv`, `cpu_read_mb` must be close to `expected_read_mb` (~1074). Otherwise
the counter unit is wrong and the other results must not be used.
