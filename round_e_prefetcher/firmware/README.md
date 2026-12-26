# Switching the X60 prefetcher on and off

Root access alone is not enough. The prefetcher is controlled by bit 5 (PFE) of the vendor CSR MSETUP
(0x7c0), which is accessible in M-mode only. Linux runs in S-mode, so two parts are needed:

| File | Purpose |
|---|---|
| `x60pf_opensbi.patch` | adds a vendor SBI call to SpacemiT's OpenSBI (`k1-bl-v2.2.y`) that reads MSETUP and sets or clears PFE. The prefetcher stays on unless the call is used. |
| `x60pf_mod/` | kernel module that makes this call on every CPU and creates `/proc/x60_pf` |

**Status:** the patch and the module compile. They have not been tested on a board.

The meaning of the bit comes from open-source firmware (OpenSBI, SpacemiT's U-Boot), not from a data
sheet. It is unknown whether PFE also controls prefetching into the L2.

## Installation

> **Warning:** writing a wrong image to the firmware partition can make the board unbootable. Use a
> separate SD card if possible, and make a backup first.

1. Find the firmware partition. **Stop if there is no partition named `opensbi`.**

   ```bash
   ls -l /dev/disk/by-partlabel/
   ```

2. Build the patched OpenSBI on a workstation (needs `u-boot-tools` for `mkimage`):

   ```bash
   git clone -b k1-bl-v2.2.y https://github.com/spacemit-com/opensbi && cd opensbi
   git apply /path/to/x60pf_opensbi.patch
   make CROSS_COMPILE=riscv64-linux-gnu- PLATFORM=generic PLATFORM_DEFCONFIG=k1_defconfig
   # result: build/platform/generic/firmware/fw_dynamic.itb
   ```

3. Back up the partition, write the new image and reboot:

   ```bash
   sudo dd if=/dev/disk/by-partlabel/opensbi of=~/opensbi_backup.img bs=1M
   sudo dd if=fw_dynamic.itb of=/dev/disk/by-partlabel/opensbi conv=fsync
   sudo reboot
   ```

4. Build and load the module on the board (needs the kernel headers):

   ```bash
   cd x60pf_mod && make && sudo insmod x60pf.ko
   cat /proc/x60_pf                 # cpu0 msetup=0x... prefetch=ON
   ```

## Use

```bash
sudo chmod 666 /proc/x60_pf         # allow use without root until the module is removed
echo 0 > /proc/x60_pf               # off on all CPUs
echo 1 > /proc/x60_pf               # on on all CPUs
echo "0 3" > /proc/x60_pf           # off on CPU 3 only
```

If the file is writable, `run_round_e.sh` repeats its tests with the prefetcher off and switches it
back on at the end. Returning from a deep idle state may switch the prefetcher on again, so the script
records the state after the run (`x60pf_after_pfoff_*.txt`).

To undo everything: `sudo rmmod x60pf`, then write `opensbi_backup.img` back and reboot.
