# Pearl Kernel (`5.10.240-Starlight-Neko-Meow`)

[简体中文](README_zh-CN.md) | English

Custom Linux `5.10.240` kernel tree for **Redmi Note 12T Pro (`pearl`)** (MediaTek Dimensity 8200-Ultra / `MT6895`, ARM64 Cortex-A55 + Cortex-A78), forked from [`Xiaomi-MT6896-OSS/android_kernel_xiaomi_mt6895`](https://github.com/Xiaomi-MT6896-OSS/android_kernel_xiaomi_mt6895) (`cc3f4cea5`).

---

## Key Customizations

### 1. Native `PAGE_SIZE`-Tuned Zstd Backend for ZRAM (`drivers/block/zram/zcomp.{h,c}`)
- Bypasses the legacy `crypto/zstd` wrapper (which ignores input size and allocates ~1.25 MB compression workspace per CPU core with a 1 MB / `windowLog=20` window at `level=3`), mirroring the Linux 6.10+ `backend_zstd` approach directly via `lib/zstd`.
- Calls `ZSTD_getParams(level, PAGE_SIZE, 0)` so `ZSTD_adjustCParams()` shrinks `windowLog`, `hashLog`, and `chainLog` to a 4 KB window (`12`), reducing per-CPU compression workspace by **~96%**:
  - Default `zstd_level=3` (`ZSTD_dfast`): ~51 KB compression workspace + ~140 KB decompression workspace per stream (fits inside L1d / L2 cache instead of thrashing L2).
  - Optional `zstd_level=1` (`ZSTD_fast`): ~35 KB compression workspace per stream.
- Uses `kvzalloc()` / `kvfree()` for stream workspaces and locks `ZSTD_parameters` into each `struct zcomp_zstd_ctx` at stream creation.
- Exposes runtime/module parameter `zram.zstd_level` (`1–22`, default `3`, sysfs `0644` at `/sys/module/zram/parameters/zstd_level`).

### 2. Hardware-Audited Kernel Trimming (`arch/arm64/configs/vendor/starlight/trim_pearl.fragment`)
Audited against `mt6895.dtb`, live device modules, `vendor_boot` first-stage ramdisk (181 `.ko` modules), `vendor_dlkm` (`modules.load`, 175 `.ko` modules), and `.ko` symbol dependencies:
- Disables unrelated non-MTK SoCs (`ARCH_QCOM`, `ARCH_HISI`, `ARCH_SPRD`, `ARCH_SUNXI`, Samsung/FSL serials, `ARM_SMMU*`) while preserving `IOMMU_IO_PGTABLE_LPAE` required by `mtk_iommu.ko`.
- Prunes 35 non-Cortex-A55/A78 CPU errata (keeping `1024718`, `1530923`, `3194386`).
- Removes unused buses/protocols (`PCI`, `CAN`, `IEEE802154`, `6LOWPAN`, `TIPC`, `L2TP`, `PPTP`, `KVM`, `VHOST_MENU`, `VSOCKETS`, `NET_VENDOR_*`) while preserving `VIRTIO` (used by MediaTek GenieZone TEE `gz_virtio_mod.ko`) and `PHYLINK` (USB Ethernet adapters `asix` / `ax88179_178a`).
- Disables `KASAN`, `KASAN_HW_TAGS`, `DEBUG_INFO`, `PAGE_OWNER`, and `ANDROID_DEBUG_SYMBOLS` alongside orphan legacy MTK chip/FPGA modules (`adsp-v1`, ISP5/ISP6s camera, `mt6359p`, `rtc-mt6397`, `tcpc_mt6360`, `st21nfc`, `st54spi`, `phy-mtk-fpgaphy`), while retaining `CONFIG_MFD_MT6397` (required at compile time by `scp_dvfs.c`) and first-stage ramdisk modules (`iommu_test.ko`, `mtk-mmc-dbg.ko`).

### 3. Additional Features & Fixes
- **Built-in Filesystems (`fs_ntfs3_btrfs.fragment`)**: Backported Paragon NTFS3 read-write driver (`fs/ntfs3/`) and Btrfs with POSIX ACL and UTF-8 NLS enabled.
- **Ashmem Fix (`drivers/staging/android/ashmem.c`)**: Restores the missing `out` label and `mutex_unlock` in `ashmem_mmap`.
- **Relaxed LKM & Clean Branding (`relaxed.fragment`, `brand_starlight.fragment`)**: Disables `CFI_CLANG`, `LTO_CLANG*`, and `MODVERSIONS` with `CONFIG_LOCALVERSION="-Starlight-Neko-Meow"` (clean `5.10.240-Starlight-Neko-Meow` release string without git SHA suffix), allowing out-of-tree KernelSU LKM and drop-in single-module rebuilds (`zram.ko`).

---

## Bundled Config Fragments

Located under `arch/arm64/configs/vendor/starlight/`:
- `relaxed.fragment`: Disables CFI/LTO/MODVERSIONS; enables kallsyms/ftrace/kprobes/ikconfig.
- `fs_ntfs3_btrfs.fragment`: Enables built-in `NTFS3_FS` (`LZX_XPRESS`, POSIX ACL) and `BTRFS_FS`.
- `trim_pearl.fragment`: Optional Pearl/MT6895 hardware-verified trimming fragment.
- `brand_starlight.fragment`: Sets clean `5.10.240-Starlight-Neko-Meow` release string.

---

## Building

Requires AOSP Clang (tested with `clang-r416183b`) and standard Linux kernel build tools (`make`, `bison`, `flex`, `bc`, `perl`, `python3`, `lz4`, `dtc`, `libssl-dev`, `libelf-dev`).

### 1. Configure & Full Build
```sh
export PATH="/path/to/clang-r416183b/bin:$PATH"
OUT=out

scripts/kconfig/merge_config.sh -m -O "$OUT" \
  arch/arm64/configs/gki_defconfig \
  arch/arm64/configs/vendor/xiaomi_mt6895.config \
  arch/arm64/configs/vendor/pearl.config \
  arch/arm64/configs/vendor/starlight/relaxed.fragment \
  arch/arm64/configs/vendor/starlight/fs_ntfs3_btrfs.fragment \
  arch/arm64/configs/vendor/starlight/brand_starlight.fragment
# Optional: append arch/arm64/configs/vendor/starlight/trim_pearl.fragment

make -C . O="$OUT" ARCH=arm64 LLVM=1 LLVM_IAS=1 -j"$(nproc)" olddefconfig
make -C . O="$OUT" ARCH=arm64 LLVM=1 LLVM_IAS=1 -j"$(nproc)" \
  Image.gz vendor/mediatek/mt6895.dtb modules
```

### 2. Single-Module Rebuild (e.g. drop-in `zram.ko` update)
```sh
make -C . O="$OUT" ARCH=arm64 LLVM=1 LLVM_IAS=1 -j"$(nproc)" M=drivers/block/zram modules
llvm-strip --strip-debug -o zram.ko "$OUT/drivers/block/zram/zram.ko"
```

### 3. Runtime Verification (on rooted device)
```sh
dmesg | grep -i zram
# Expected: zram: using native zstd backend (level=3, cwksp=... B, dwksp=... B)

cat /sys/module/zram/parameters/zstd_level
cat /sys/block/zram0/comp_algorithm
```

---

## Credits & License
- Licensed under the GNU General Public License v2.0 (`GPL-2.0`).
- Upstream kernel base: [`Xiaomi-MT6896-OSS/android_kernel_xiaomi_mt6895`](https://github.com/Xiaomi-MT6896-OSS/android_kernel_xiaomi_mt6895) & XagaForge contributors.
- NTFS3 driver backport from upstream Linux / Paragon Software.
- KernelSU LKM ecosystem (`KernelSU` / `KernelSU-Next`).
