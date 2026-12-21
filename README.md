# Pearl Kernel (`5.10.240-Starlight-Neko-Meow`)

[简体中文](README_zh-CN.md) | English

Custom Linux `5.10.240` kernel tree for **Redmi Note 12T Pro (`pearl`)** (MediaTek Dimensity 8200-Ultra / `MT6895`, ARM64 Cortex-A55 + Cortex-A78), forked from [`Xiaomi-MT6896-OSS/android_kernel_xiaomi_mt6895`](https://github.com/Xiaomi-MT6896-OSS/android_kernel_xiaomi_mt6895) (`cc3f4cea5`).

---

## Key Customizations

### 1. Upgraded `lib/zstd` 1.5.2 & Native `PAGE_SIZE`-Tuned Zstd Backend (`drivers/block/zram/zcomp.{h,c}`)
- Upgrades in-tree `lib/zstd` from legacy 1.3.x to **1.5.2** (from Linux `v6.6.80`, commit `38f0bec45`), adding `CONFIG_ZSTD_COMMON` (`select XXHASH`) in `lib/Kconfig` and adapting all 9 kernel callers to the lowercase 1.5.2 API (`drivers/block/zram/zcomp.c`, `fs/incfs/data_mgmt.{h,c}`, `crypto/zstd.c`, `fs/btrfs/zstd.c`, `fs/f2fs/compress.c`, `fs/f2fs/super.c`, `fs/pstore/platform.c`, `fs/squashfs/zstd_wrapper.c`, and `lib/decompress_unzstd.c`).
- Bypasses the legacy `crypto/zstd` wrapper (which ignores input size and allocates ~1.25 MB compression workspace per CPU core with a 1 MB / `windowLog=20` window at `level=3`), mirroring the Linux 6.10+ `backend_zstd` approach directly via `lib/zstd` 1.5.2 (`zstd_get_params`, `zstd_cctx_workspace_bound`, `zstd_init_cctx`, `zstd_compress_cctx`, `zstd_dctx_workspace_bound`, `zstd_init_dctx`, `zstd_decompress_dctx`, `zstd_is_error`, `zstd_max_clevel`).
- Calls `zstd_get_params(level, PAGE_SIZE, 0)` so window/hash/chain logs shrink to a 4 KB window (`12`), reducing per-CPU compression workspace by **~96%**:
  - Default `zstd_level=3` (`ZSTD_dfast`): ~51 KB compression workspace + ~140 KB decompression workspace per stream (fits inside L1d / L2 cache instead of thrashing L2).
  - Optional `zstd_level=1` (`ZSTD_fast`): ~35 KB compression workspace per stream.
- Uses `kvzalloc()` / `kvfree()` for stream workspaces and locks `struct zstd_parameters` into each `struct zcomp_zstd_ctx` at stream creation.
- Exposes runtime/module parameter `zram.zstd_level` (`1–22`, default `3`, sysfs `0644` at `/sys/module/zram/parameters/zstd_level`).

### 2. Hardware-Audited Kernel Trimming (`arch/arm64/configs/vendor/starlight/trim_pearl.fragment`)
Audited against `mt6895.dtb`, live device modules, `vendor_boot` first-stage ramdisk (181 `.ko` modules), `vendor_dlkm` (`modules.load`, 175 `.ko` modules), and `.ko` symbol dependencies:
- Disables unrelated non-MTK SoCs (`ARCH_QCOM`, `ARCH_HISI`, `ARCH_SPRD`, `ARCH_SUNXI`, Samsung/FSL serials, `ARM_SMMU*`) while preserving `IOMMU_IO_PGTABLE_LPAE` required by `mtk_iommu.ko`.
- Prunes 35 non-Cortex-A55/A78 CPU errata (keeping `1024718`, `1530923`, `3194386`).
- Removes unused buses/protocols (`PCI`, `CAN`, `IEEE802154`, `6LOWPAN`, `TIPC`, `L2TP`, `PPTP`, `KVM`, `VHOST_MENU`, `VSOCKETS`, `NET_VENDOR_*`) while preserving `VIRTIO` (used by MediaTek GenieZone TEE `gz_virtio_mod.ko`) and `PHYLINK` (USB Ethernet adapters `asix` / `ax88179_178a`).
- Disables `KASAN`, `KASAN_HW_TAGS`, `DEBUG_INFO`, `PAGE_OWNER`, and `ANDROID_DEBUG_SYMBOLS` alongside orphan legacy MTK chip/FPGA modules (`adsp-v1`, ISP5/ISP6s camera, `mt6359p`, `rtc-mt6397`, `tcpc_mt6360`, `st21nfc`, `st54spi`, `phy-mtk-fpgaphy`), while retaining `CONFIG_MFD_MT6397` (required at compile time by `scp_dvfs.c`) and first-stage ramdisk modules (`iommu_test.ko`, `mtk-mmc-dbg.ko`).

### 3. Built-in Full nftables Support (`arch/arm64/configs/vendor/starlight/net_nftables.fragment`)
Enables **47 built-in (`=y`)** netfilter/nftables options covering full routing, firewalling, and transparent proxy stacks without external modules:
- **Table families**: `inet`, `ipv4`, `ipv6`, `arp`, `netdev`, and `bridge` (`NF_TABLES`, `NF_TABLES_INET`, `NF_TABLES_IPV4`, `NF_TABLES_IPV6`, `NF_TABLES_ARP`, `NF_TABLES_NETDEV`, `NF_TABLES_BRIDGE`).
- **Transparent proxy & firewall expressions**: `TPROXY`, `SOCKET`, `REDIRECT` (`NFT_REDIR`), `MASQ`, `NAT`, `CT`, `COUNTER`, `REJECT` (`NFT_REJECT`, `NFT_REJECT_INET`, `NFT_REJECT_IPV4`, `NFT_REJECT_IPV6`), `LIMIT`, `CONNLIMIT`, `QUOTA`, `QUEUE`, `LOG`, `TUNNEL`, `OBJREF`, `HASH`, `NUMGEN`, `FIB` (`NFT_FIB`, `NFT_FIB_IPV4`, `NFT_FIB_IPV6`, `NFT_FIB_INET`, `NFT_FIB_NETDEV`), `XFRM`, `OSF`, and `SYNPROXY`.
- **`iptables-nft` compatibility**: `NFT_COMPAT`.
- **Flow table offload, packet dup/fwd, bridge & conntrack netlink glue**: `NF_FLOW_TABLE`, `NF_FLOW_TABLE_INET`, `NFT_FLOW_OFFLOAD`, `NF_DUP_NETDEV`, `NFT_DUP_NETDEV`, `NFT_FWD_NETDEV`, `NFT_DUP_IPV4`, `NFT_DUP_IPV6`, `NFT_BRIDGE_META`, `NFT_BRIDGE_REJECT`, and `NETFILTER_NETLINK_GLUE_CT`.

> **Critical ABI Note**: Enabling `CONFIG_NF_TABLES` adds `struct netns_nftables nft;` to `struct net` (`include/net/net_namespace.h`), MGLRU changes memory-management structures, and `lib/zstd` 1.5.2 switches exported symbols to lowercase `zstd_*` (and this kernel disables `MODVERSIONS`/`CFI`/`LTO`). Upgrading from an older Starlight build requires **synchronized 3-partition flashing via `fastbootd`** (`boot`, `vendor_boot`, and `vendor_dlkm`) plus refreshing `kernelsu.ko` in `boot`. The updated `zram.ko` is already bundled inside `vendor_dlkm` (if you previously installed the legacy `a_pearl_zram_zstd` KernelSU module, uninstall it so it does not bind-mount an older `zram.ko`).

### 4. Multi-Gen LRU (MGLRU) & Default `fq` Qdisc (`arch/arm64/configs/vendor/starlight/perf_mglru_fq.fragment`)
- **MGLRU (`android13-5.10-lts` `70bb22b`, Linux `5.10.276`, commit `cd1f7779a`)**: Backports full Multi-Gen LRU across 32 files while preserving all **26** `trace_android_vh_*` vendor hooks in `mm/vmscan.c`. Verified `page->flags` layout: `NR_PAGEFLAGS=29`, `LRU_GEN_WIDTH=3`, `__LRU_REFS_WIDTH=2` (28 spare bits remaining on 64-bit ARM64).
- **Default config**: `CONFIG_LRU_GEN=y`, `CONFIG_LRU_GEN_ENABLED=y`, `# CONFIG_LRU_GEN_STATS is not set`.
- **Fair Queue (`fq`) default qdisc for built-in BBRv3**: `CONFIG_NET_SCH_DEFAULT=y`, `CONFIG_DEFAULT_FQ=y`, `CONFIG_DEFAULT_NET_SCH="fq"` (`CONFIG_NET_SCH_FQ=y`), paired with built-in `CONFIG_TCP_CONG_BBR=y` and `CONFIG_DEFAULT_TCP_CONG="bbr"`.

### 5. Additional Features & Fixes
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
- `net_nftables.fragment`: Enables full built-in (`=y`) nftables support (47 options including `inet`/`ipv4`/`ipv6`/`arp`/`netdev`/`bridge`, `TPROXY`/`SOCKET`/`REDIRECT`/`MASQ`/`NAT`/`CT`, `NFT_COMPAT`, and flow offload).
- `perf_mglru_fq.fragment`: Enables MGLRU by default (`CONFIG_LRU_GEN=y`, `CONFIG_LRU_GEN_ENABLED=y`, `# CONFIG_LRU_GEN_STATS is not set`) and sets `fq` as the default packet scheduler (`CONFIG_NET_SCH_DEFAULT=y`, `CONFIG_DEFAULT_FQ=y`, `CONFIG_DEFAULT_NET_SCH="fq"`) for built-in BBRv3.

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
  arch/arm64/configs/vendor/starlight/brand_starlight.fragment \
  arch/arm64/configs/vendor/starlight/net_nftables.fragment \
  arch/arm64/configs/vendor/starlight/perf_mglru_fq.fragment
# Optional: append arch/arm64/configs/vendor/starlight/trim_pearl.fragment

make -C . O="$OUT" ARCH=arm64 LLVM=1 LLVM_IAS=1 -j"$(nproc)" olddefconfig
make -C . O="$OUT" ARCH=arm64 LLVM=1 LLVM_IAS=1 LOCALVERSION="" -j"$(nproc)" \
  Image.gz vendor/mediatek/mt6895.dtb modules
# Passing LOCALVERSION="" avoids a trailing "+" on untagged git trees.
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

zcat /proc/config.gz | grep NF_TABLES
nft list ruleset

cat /sys/kernel/mm/lru_gen/enabled
sysctl net.ipv4.tcp_congestion_control net.core.default_qdisc
```

---

## Credits & License
- Licensed under the GNU General Public License v2.0 (`GPL-2.0`).
- Upstream kernel base: [`Xiaomi-MT6896-OSS/android_kernel_xiaomi_mt6895`](https://github.com/Xiaomi-MT6896-OSS/android_kernel_xiaomi_mt6895) & XagaForge contributors.
- NTFS3 driver backport from upstream Linux / Paragon Software.
- KernelSU LKM ecosystem (`KernelSU` / `KernelSU-Next`).
