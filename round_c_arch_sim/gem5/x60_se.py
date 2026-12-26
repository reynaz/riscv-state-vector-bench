"""gem5 model of a single core SIMILAR to the SpacemiT X60 (syscall emulation mode).

This is not an exact model of the X60: it is an in-order core (MinorCPU) with the cache sizes read
from the board. Its purpose is to show how the time per target qubit changes with the prefetcher.

Usage:
    gem5.opt -d m5out/<name> x60_se.py --bin gs_sim --args "20 7" --l1pf <kind> --l2pf <kind>

Model:
    CPU     RiscvMinorCPU at 1.8 GHz
    L1D     32 KiB, 4-way, 64 B lines; L1I the same size
    L2      512 KiB, 16-way (one core, so no sharing inside the cluster)
    Memory  --mem; if gem5 lacks that model, an LPDDR4 model, otherwise DDR4_2400_8x8
            (gem5 26.0 has no LPDDR4, so DDR4_2400_8x8 is used)
The latencies of the X60 are not documented and the model is not calibrated against lat_chase.
Compare slowdowns relative to q=0, not absolute times.
"""
import argparse

import m5
from m5.objects import *  # noqa: F403  (gem5 configuration scripts use its SimObjects this way)

PREFETCHERS = {
    "stride": "StridePrefetcher",  # constant stride per program counter
    "tagged": "TaggedPrefetcher",  # next line(s)
    "bop": "BOPPrefetcher",  # bop, spp, ampm: patterns inside a page or region
    "spp": "SignaturePathPrefetcher",
    "ampm": "AMPMPrefetcher",
    "dcpt": "DCPTPrefetcher",  # sequence of address deltas per program counter
}
FALLBACK_MEMORY = "DDR4_2400_8x8"


def parse_args():
    parser = argparse.ArgumentParser()
    parser.add_argument("--bin", required=True)
    parser.add_argument("--args", default="20 0")
    parser.add_argument("--l1pf", default="none", choices=["none", *PREFETCHERS])
    parser.add_argument("--l2pf", default="none", choices=["none", *PREFETCHERS])
    parser.add_argument("--pfdegree", type=int, default=4, help="degree of stride and tagged")
    parser.add_argument("--l1lat", type=int, default=3, help="L1D latency in cycles")
    parser.add_argument("--l2lat", type=int, default=15, help="L2 latency in cycles")
    parser.add_argument("--mem", default="LPDDR4_3200_2x16")
    parser.add_argument("--freq", default="1.8GHz")
    return parser.parse_args()


def make_prefetcher(kind, degree):
    class_name = PREFETCHERS[kind]
    prefetcher_class = getattr(m5.objects, class_name, None)
    if prefetcher_class is None:
        raise SystemExit(f"ERROR: this gem5 version has no {class_name}")
    if kind in ("stride", "tagged"):
        return prefetcher_class(degree=degree)
    return prefetcher_class()


def select_memory(requested):
    """Memory class names differ between gem5 versions; fall back to one that exists."""
    available = sorted(n for n in dir(m5.objects) if n.startswith(("LPDDR", "DDR", "HBM")))
    if requested in available:
        return requested
    print(f"WARNING: this gem5 version has no '{requested}'. Available: {', '.join(available)}")
    lpddr4 = [name for name in available if name.startswith("LPDDR4")]
    if lpddr4:
        return lpddr4[0]
    return FALLBACK_MEMORY if FALLBACK_MEMORY in available else available[0]


args = parse_args()


class L1D(Cache):  # noqa: F405
    size = "32KiB"
    assoc = 4
    tag_latency = args.l1lat
    data_latency = args.l1lat
    response_latency = 1
    mshrs = 8
    tgts_per_mshr = 16


class L1I(Cache):  # noqa: F405
    size = "32KiB"
    assoc = 4
    tag_latency = 1
    data_latency = 1
    response_latency = 1
    mshrs = 4
    tgts_per_mshr = 8


class L2(Cache):  # noqa: F405
    size = "512KiB"
    assoc = 16
    tag_latency = args.l2lat
    data_latency = args.l2lat
    response_latency = 2
    mshrs = 32
    tgts_per_mshr = 12


# ruff: noqa: F405
system = System()
system.clk_domain = SrcClockDomain(clock=args.freq, voltage_domain=VoltageDomain())
system.mem_mode = "timing"
system.mem_ranges = [AddrRange("4GiB")]

system.cpu = RiscvMinorCPU()
system.cpu.icache = L1I()
system.cpu.dcache = L1D()
if args.l1pf != "none":
    system.cpu.dcache.prefetcher = make_prefetcher(args.l1pf, args.pfdegree)
system.cpu.icache_port = system.cpu.icache.cpu_side
system.cpu.dcache_port = system.cpu.dcache.cpu_side

system.l2bus = L2XBar()
system.cpu.icache.mem_side = system.l2bus.cpu_side_ports
system.cpu.dcache.mem_side = system.l2bus.cpu_side_ports
system.l2cache = L2()
if args.l2pf != "none":
    system.l2cache.prefetcher = make_prefetcher(args.l2pf, args.pfdegree)
system.l2cache.cpu_side = system.l2bus.mem_side_ports

system.membus = SystemXBar()
system.l2cache.mem_side = system.membus.cpu_side_ports
system.cpu.createInterruptController()
system.system_port = system.membus.cpu_side_ports

memory_name = select_memory(args.mem)
print(f"memory model: {memory_name}")
system.mem_ctrl = MemCtrl()
system.mem_ctrl.dram = getattr(m5.objects, memory_name)(range=system.mem_ranges[0])
system.mem_ctrl.port = system.membus.mem_side_ports

system.workload = SEWorkload.init_compatible(args.bin)
process = Process()
process.cmd = [args.bin, *args.args.split()]
system.cpu.workload = process
system.cpu.createThreads()

root = Root(full_system=False, system=system)
m5.instantiate()
event = m5.simulate()
print(f"finished at tick {m5.curTick()}: {event.getCause()}")
