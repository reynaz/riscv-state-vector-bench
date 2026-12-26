# Round E: the prefetcher and the slowdown at q = 7–8

Questions:

1. Which access patterns does the X60 prefetcher recognise?
2. Does cache blocking, software prefetch or a sequential pre-read remove the slowdown at q = 7–8?
3. What happens when the prefetcher is switched off? (needs changes to the firmware, see
   [`firmware/`](firmware))

```bash
bash round_e_prefetcher/scripts/run_round_e.sh             # on the board, ~5-8 min
bash round_e_prefetcher/scripts/run_round_e_circuits.sh    # whole circuits, ~12-14 min
bash round_e_prefetcher/scripts/demo.sh                    # short live demo, ~1 min
```

## `pf_probe`: which patterns are prefetched

The X60 is in-order and stalls when a loaded value is used. Without a prefetcher every new line costs
about 172 ns; for a recognised pattern it costs a few ns to about 20 ns.

| Test | Varies | Shows |
|---|---|---|
| `stride` | step of a single stream, 8 B to 16 KiB | largest stride that is prefetched |
| `runs` | read R bytes, skip R bytes | lines lost at the start of every run |
| `pair` | the two streams of a gate, without arithmetic | whether the memory pattern alone is slow |
| `streams` | number of independent streams | how many streams are tracked |
| `chunks` | sequential chunks in random order | training length, effect of page boundaries |
| `chase` | dependent loads: sequential, strided, random | random: no prefetcher can help (control) |
| `gather` | independent random loads | whether the core overlaps misses |

## `gate_pf`: mitigations for a single gate

| Mode | Meaning |
|---|---|
| `base` | every gate is a full pass over the vector |
| `blk` | cache blocking with 64 KiB chunks |
| `blk_touch` | `blk`, and every chunk is first read sequentially |
| `swpf` | `base` with software prefetch, 16 lines ahead |
| `blk_swpf` | `blk` with software prefetch in the first gate |

`G` is the number of consecutive gates on the same qubit. With `G=1` blocking cannot save any DRAM
traffic. `gate_pf k` runs fused gates on several qubits, `gate_pf check` compares all modes with `base`.

Slowdown relative to q = 0 of the same mode (n = 22, `G=4`):

| Mode | q = 7 | q = 8 |
|---|---|---|
| `base` | 112 % | 77 % |
| `swpf` | 85 % | 15 % |
| `blk` | 33 % | 23 % |
| `blk_touch` | 17 % | 15 % |

Source: `results/2026-12-16/gate_pf_q_n22_pfon_201840.csv`
