# Pearl Kernel (`5.10.276-Starlight-Neko-Meow`)

简体中文 | [English](README.md)

适用于 **Redmi Note 12T Pro (`pearl`)**（联发科天玑 8200-Ultra / `MT6895`，ARM64 Cortex-A55 + Cortex-A78）的自定义 Linux `5.10.276` LTS（最终 EOL 版本，2026-12-01）内核源码树，最初基于 [`Xiaomi-MT6896-OSS/android_kernel_xiaomi_mt6895`](https://github.com/Xiaomi-MT6896-OSS/android_kernel_xiaomi_mt6895)（`cc3f4cea5`，Linux `5.10.240`）构建，并已合并升级 `v5.10.240..v5.10.276`。

---

## 主要定制与优化内容

### 1. 升级 `lib/zstd` 1.5.2 与 ZRAM 原生 `PAGE_SIZE` 裁剪版 Zstd 后端（`drivers/block/zram/zcomp.{h,c}`）
- 将树内 `lib/zstd` 从旧版 1.3.x 整体升级至 **1.5.2**（来源 Linux `v6.6.80`，提交 `38f0bec45`），在 `lib/Kconfig` 新增 `CONFIG_ZSTD_COMMON`（`select XXHASH`），并将全部 9 处内核调用点适配为小写 1.5.2 API（`drivers/block/zram/zcomp.c`、`fs/incfs/data_mgmt.{h,c}`、`crypto/zstd.c`、`fs/btrfs/zstd.c`、`fs/f2fs/compress.c`、`fs/f2fs/super.c`、`fs/pstore/platform.c`、`fs/squashfs/zstd_wrapper.c`、`lib/decompress_unzstd.c`）。
- 绕过旧版通用 `crypto/zstd` 包装层（原接口初始化时传 `srcSize=0`，在默认 `level=3` 下按 `windowLog=20` / 1 MB 窗口分配工作区，每核心光压缩工作区就占用 ~1.25 MB 内存且严重污染 L2 缓存），参考 Linux 6.10+ 的 `backend_zstd` 思路，直接在 `zram` 中接入原生 `lib/zstd` 1.5.2 接口（`zstd_get_params`、`zstd_cctx_workspace_bound`、`zstd_init_cctx`、`zstd_compress_cctx`、`zstd_dctx_workspace_bound`、`zstd_init_dctx`、`zstd_decompress_dctx`、`zstd_is_error`、`zstd_max_clevel`）。
- 初始化时传入 `zstd_get_params(level, PAGE_SIZE, 0)`，将 `windowLog`、`hashLog` 与 `chainLog` 统一收紧到 4 KB 窗口（`12`），单核压缩工作区体积锐减 **~96%**：
  - 默认 `zstd_level=3`（`ZSTD_dfast`）：每流仅约 **~51 KB** 压缩工作区 + **~140 KB** 解压工作区（可稳稳留在 L1d / L2 缓存内，不再洗穿 L2 缓存）。
  - 可选 `zstd_level=1`（`ZSTD_fast`）：每流仅约 **~35 KB** 压缩工作区。
- 使用 `kvzalloc()` / `kvfree()` 分配流工作区，并在创建 `struct zcomp_zstd_ctx` 时锁定对应的 `struct zstd_parameters`，避免运行时调整参数导致缓冲区越界。
- 提供可动态调节的模块参数 `zram.zstd_level`（范围 `1–22`，默认 `3`，sysfs 权限 `0644`，路径 `/sys/module/zram/parameters/zstd_level`）。

### 2. 基于实机硬件审计的内核精简（`arch/arm64/configs/vendor/starlight/trim_pearl.fragment`）
对照 `mt6895.dtb`、实机运行态模块、`vendor_boot` 第一阶段 ramdisk（181 个 `.ko`）、`vendor_dlkm`（`modules.load` 共 175 个 `.ko`）与全量 `.ko` 符号依赖表完成精细裁剪：
- 禁用高通、海思、展锐、全志、三星与 Freescale 等非联发科平台代码及 `ARM_SMMU*`（保留 `mtk_iommu.ko` 依赖的 `IOMMU_IO_PGTABLE_LPAE`）。
- 裁剪 35 项非 Cortex-A55 / Cortex-A78 的 CPU Errata 补丁（仅保留 `1024718`、`1530923`、`3194386`）。
- 移除手机无硬件的总线与协议（`PCI`、`CAN`、`IEEE802154`、`6LOWPAN`、`TIPC`、`L2TP`、`PPTP`、`KVM`、`VHOST_MENU`、`VSOCKETS`、`NET_VENDOR_*` 有线网卡菜单），同时精确保留联发科 GenieZone TEE（`gz_virtio_mod.ko`）依赖的 `VIRTIO` 与 USB 网卡（`asix`、`ax88179_178a`）依赖的 `PHYLINK`。
- 关闭 `KASAN`、`KASAN_HW_TAGS`、`DEBUG_INFO`、`PAGE_OWNER`、`ANDROID_DEBUG_SYMBOLS` 与无关的旧代联发科芯片/FPGA 测试模块（`adsp-v1`、ISP5/ISP6s 相机模块、`mt6359p`、`rtc-mt6397`、`tcpc_mt6360`、`st21nfc`、`st54spi`、`phy-mtk-fpgaphy`），并保留编译期头文件依赖的 `CONFIG_MFD_MT6397`（`scp_dvfs.c` 使用）以及原厂第一阶段 ramdisk 必需的 `iommu_test.ko`、`mtk-mmc-dbg.ko`。

### 3. 内置完整 nftables 支持（`arch/arm64/configs/vendor/starlight/net_nftables.fragment`）
共启用 **47 项内置（`=y`）** `netfilter`/`nftables` 配置，无需额外加载模块即可覆盖完整防火墙、路由与透明代理能力：
- **表族支持**：`inet`、`ipv4`、`ipv6`、`arp`、`netdev`、`bridge`（`NF_TABLES`、`NF_TABLES_INET`、`NF_TABLES_IPV4`、`NF_TABLES_IPV6`、`NF_TABLES_ARP`、`NF_TABLES_NETDEV`、`NF_TABLES_BRIDGE`）。
- **透明代理与防火墙表达式**：`TPROXY`、`SOCKET`、`REDIRECT`（`NFT_REDIR`）、`MASQ`、`NAT`、`CT`、`COUNTER`、`REJECT`（`NFT_REJECT`、`NFT_REJECT_INET`、`NFT_REJECT_IPV4`、`NFT_REJECT_IPV6`）、`LIMIT`、`CONNLIMIT`、`QUOTA`、`QUEUE`、`LOG`、`TUNNEL`、`OBJREF`、`HASH`、`NUMGEN`、`FIB`（`NFT_FIB`、`NFT_FIB_IPV4`、`NFT_FIB_IPV6`、`NFT_FIB_INET`、`NFT_FIB_NETDEV`）、`XFRM`、`OSF`、`SYNPROXY`。
- **`iptables-nft` 兼容层**：`NFT_COMPAT`。
- **流表卸载、数据包复制/转发、bridge 扩展与 conntrack netlink 胶水层**：`NF_FLOW_TABLE`、`NF_FLOW_TABLE_INET`、`NFT_FLOW_OFFLOAD`、`NF_DUP_NETDEV`、`NFT_DUP_NETDEV`、`NFT_FWD_NETDEV`、`NFT_DUP_IPV4`、`NFT_DUP_IPV6`、`NFT_BRIDGE_META`、`NFT_BRIDGE_REJECT`、`NETFILTER_NETLINK_GLUE_CT`。

> **重要 ABI 提示**：开启 `CONFIG_NF_TABLES` 会在 `include/net/net_namespace.h` 的 `struct net` 中新增 `struct netns_nftables nft;`，MGLRU 调整了内存管理结构，且 `lib/zstd` 1.5.2 将导出符号切换为小写 `zstd_*` API（同时本内核关闭了 `MODVERSIONS`/`CFI`/`LTO`）。因此如果你从旧版 Starlight 内核升级，必须通过 **`fastbootd` 同步刷写 `boot`、`vendor_boot`、`vendor_dlkm` 三个分区**，并同步更新 `boot` 中的 `kernelsu.ko`。新版 `zram.ko` 已直接随 `vendor_dlkm` 打包（如果之前安装过旧版 `a_pearl_zram_zstd` KernelSU 模块，请在管理器中卸载，避免其 bind mount 覆盖新版 `zram.ko`）。

### 4. 多代 LRU（MGLRU）与默认 `fq` 队列调度（`arch/arm64/configs/vendor/starlight/perf_mglru_fq.fragment`）
- **MGLRU（来源 `android13-5.10-lts` `70bb22b` / Linux `5.10.276`，提交 `cd1f7779a`）**：共改动 32 个文件，完整保留 `mm/vmscan.c` 中全部 **26** 个 `trace_android_vh_*` 厂商钩子。64 位 `page->flags` 位宽核验：`NR_PAGEFLAGS=29`、`LRU_GEN_WIDTH=3`、`__LRU_REFS_WIDTH=2`，仍剩余 **28 个空闲位**。
- **默认开启**：`CONFIG_LRU_GEN=y`、`CONFIG_LRU_GEN_ENABLED=y`、`# CONFIG_LRU_GEN_STATS is not set`。
- **配合内置 BBRv3 的默认 `fq` 调度器**：`CONFIG_NET_SCH_DEFAULT=y`、`CONFIG_DEFAULT_FQ=y`、`CONFIG_DEFAULT_NET_SCH="fq"`（`CONFIG_NET_SCH_FQ=y`），搭配内置 `CONFIG_TCP_CONG_BBR=y` 与 `CONFIG_DEFAULT_TCP_CONG="bbr"`。

### 5. Linux `5.10.276` LTS 升级与 Android `fs/fuse/` 安全修复
- **LTS 升级（`v5.10.240..v5.10.276`）**：合入 Linux `5.10.241..5.10.276` 全部上游安全与稳定性补丁（最终 EOL 版本，2026-12-01；全树 `5780 files changed, 89063 insertions(+), 53503 deletions(-)`，另新增 50 个上游文件），完整保留 `lib/zstd` 1.5.2、MGLRU + `mm/vmscan.c` 全部 26 个 `trace_android_vh_*` 厂商钩子、原生 `PAGE_SIZE` `zram` zstd 后端、`fs/ntfs3`、`ashmem.c` 修复、内置 nftables（47 项）与默认 `fq` + BBRv3。
- **Android `fs/fuse/` 安全修复（来源 `android13-5.10-lts` `70bb22b`）**：
  - `fuse_i.h`：新增 `fuse_entry_bpf_put()` 与 `fuse_bpf_backing_allowed()`（将 FUSE-BPF lookup backing 限制在 `!default_permissions && minor >= 31`）。
  - `backing.c`：修复 `inode_unlock` 顺序、`IS_ERR(newent)` 前 `inode = NULL`（防 double-`iput`）、`fuse_backing_mmap` 中 `swap(vma->vm_file, backing_file)`、`FUSE_ACTION_{REMOVE,REPLACE}` 的 `xchg` 与 NULL 检查、`feb->bpf_file = NULL`（防 double-`fput`）、`fuse_entry_bpf_put` 与 `fuse_iget_backing(..., 0, d_inode(...))`。
  - `dev.c`：接入 `fuse_bpf_backing_allowed` 门控、lookup reply 合法性校验（仅允许 `S_ISREG|S_ISDIR`、拒绝 `FUSE_SUPER_MAGIC` 且校验 `s_stack_depth < FILESYSTEM_MAX_STACK_DEPTH`）、修复 `FUSE_CANONICAL_PATH` 边界与 NUL 终止问题。
  - `dir.c`：补全 `fuse_entry_bpf_put` 生命周期与 `fuse_bpf_backing_allowed` 门控。
  - `inode.c`：将 `fuse_init_inode` 移入 `I_NEW`、`OPT_ROOT_DIR` 拒绝 FUSE 或叠层过深的 `root_dir` 并设置 `fm->sb->s_stack_depth`。
  - `passthrough.c`、`Kconfig`、`Makefile`、`acl.c`、`dax.c`、`xattr.c` 与 `android13-5.10-lts` `70bb22b` 字节一致。
- **Android 5.10 FUSE Passthrough 说明**：Android 5.10 的 Kconfig 中**不存在 `CONFIG_FUSE_PASSTHROUGH`**（那是 Linux 6.9+ 才引入的选项）；开启 `CONFIG_FUSE_FS=y` 时，`fs/fuse/passthrough.c` 会无条件编入 `fuse-y`，且 `fs/fuse/inode.c` 默认通告 `FUSE_PASSTHROUGH`（运行期用户态开关：`getprop persist.sys.fuse.passthrough.enable`）。

### 6. 其他特性与修复
- **内置文件系统支持（`fs_ntfs3_btrfs.fragment`）**：向后移植 Paragon NTFS3 读写驱动（`fs/ntfs3/`）并内置 Btrfs 文件系统支持（含 POSIX ACL 与 UTF-8 NLS）。
- **Ashmem 内存映射修复（`drivers/staging/android/ashmem.c`）**：补回 `ashmem_mmap` 中缺失的 `out` 标签与 `mutex_unlock`，避免异常路径死锁。
- **宽松 LKM 与版本标识定制（`relaxed.fragment`、`brand_starlight.fragment`）**：关闭 `CFI_CLANG`、`LTO_CLANG*`、`MODVERSIONS`，并将内核版本串固定为干净的 `5.10.276-Starlight-Neko-Meow`（不带 git SHA 后缀），完美兼容外部 KernelSU LKM 以及单模块热替换编译（如直接替换 `zram.ko` 而无需重刷整包）。

---

## 随树附带的配置片段

全部位于 `arch/arm64/configs/vendor/starlight/` 目录：
- `relaxed.fragment`：关闭 CFI / LTO / MODVERSIONS，开启 kallsyms / ftrace / kprobes / ikconfig 等开发观测能力。
- `fs_ntfs3_btrfs.fragment`：启用内置 `NTFS3_FS`（含 `LZX_XPRESS` 与 POSIX ACL）及 `BTRFS_FS`。
- `trim_pearl.fragment`：面向 Pearl / MT6895 实机核验过的可选精简配置片段。
- `brand_starlight.fragment`：设定纯净的 `5.10.276-Starlight-Neko-Meow` 内核版本号。
- `net_nftables.fragment`：内置启用完整（`=y`）nftables 支持（共 47 项，含 `inet`/`ipv4`/`ipv6`/`arp`/`netdev`/`bridge`、`TPROXY`/`SOCKET`/`REDIRECT`/`MASQ`/`NAT`/`CT`、`NFT_COMPAT` 与流表卸载）。
- `perf_mglru_fq.fragment`：默认开启 MGLRU（`CONFIG_LRU_GEN=y`、`CONFIG_LRU_GEN_ENABLED=y`、`# CONFIG_LRU_GEN_STATS is not set`），并将默认队列调度器设为 `fq`（`CONFIG_NET_SCH_DEFAULT=y`、`CONFIG_DEFAULT_FQ=y`、`CONFIG_DEFAULT_NET_SCH="fq"`）以配合内置 BBRv3。

---

## 编译指南

需要 AOSP Clang（实测基于 `clang-r416183b`）以及常见 Linux 内核宿主机构建工具（`make`、`bison`、`flex`、`bc`、`perl`、`python3`、`lz4`、`dtc`、`libssl-dev`、`libelf-dev`）。

### 1. 生成配置并完整编译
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
# 可选：如果希望精简无用芯片与调试段，可再追加 arch/arm64/configs/vendor/starlight/trim_pearl.fragment

make -C . O="$OUT" ARCH=arm64 LLVM=1 LLVM_IAS=1 -j"$(nproc)" olddefconfig
make -C . O="$OUT" ARCH=arm64 LLVM=1 LLVM_IAS=1 LOCALVERSION="" -j"$(nproc)" \
  Image.gz vendor/mediatek/mt6895.dtb modules
# 传入 LOCALVERSION="" 可避免未打 tag 的 Git 树在版本号末尾追加 "+" 后缀。
```

### 2. 单模块增量重编（例如热替换 `zram.ko`）
```sh
make -C . O="$OUT" ARCH=arm64 LLVM=1 LLVM_IAS=1 -j"$(nproc)" M=drivers/block/zram modules
llvm-strip --strip-debug -o zram.ko "$OUT/drivers/block/zram/zram.ko"
```

### 3. 实机运行期检查（需要 Root 权限）
```sh
dmesg | grep -i zram
# 预期输出类似：zram: using native zstd backend (level=3, cwksp=... B, dwksp=... B)

cat /sys/module/zram/parameters/zstd_level
cat /sys/block/zram0/comp_algorithm

zcat /proc/config.gz | grep NF_TABLES
nft list ruleset

cat /sys/kernel/mm/lru_gen/enabled
sysctl net.ipv4.tcp_congestion_control net.core.default_qdisc
getprop persist.sys.fuse.passthrough.enable
```

### 4. 最新三分区构建产物摘要（`5.10.276-Starlight-Neko-Meow`）
- **模块**：树内剥离模块共 **409** 个 `.ko`（`vermagic=5.10.276-Starlight-Neko-Meow SMP preempt mod_unload aarch64`）；`vendor_boot` 替换 **181** 个一阶段 `.ko`（含新 `mt6895.dtb`，`327,280` B）；`vendor_dlkm` 收录 **409** 个 `.ko` + 4 个元数据文件（`modules.load` 共 **175** 项，**0** 缺失；`e2fsck -fn` 校验干净：`431/17408 files (1.2% non-contiguous), 14315/17408 blocks`）。
- **`Image.gz`**：`15,234,117` B（`sha256=09b0485e434fa92a0d45d11ed05580c5a06024b90797fe1c43a91aae19302935`）
- **`boot_pearl_starlight_clean.img`**：`18,128,896` B（`sha256=acb662c3c7ef90e22aad0f9f7850b72faebe5248cfd4702ca63318db03f3e500`）
- **`boot_pearl_starlight_ksu_lkm.img`**：`18,608,128` B（`sha256=e0a1f06b3ea95d53c7b6224bc9f6f557b96ba440dc6c393bc853f6ab2e4e2739`；`kernelsu.ko` `v3.3.2` / `fdd2012b` / `KSU_VERSION=32767`，`330,176` B，`sha256=c96bbf5f2d87de7f251b8de13b58c546573386a92d13e001c0c886135cc6578b`）
- **`vendor_boot_pearl_starlight.img`**：`27,525,120` B（`sha256=fe11258c7c7573046d1ad30dce3cbd013757ca78b8ee08d91c7b02e70d042fba`）
- **`vendor_dlkm_pearl_starlight.img`**：`71,303,168` B / `68 MiB` ext4（`sha256=f346e3d157f2a13cb13df733e0d470703edd3077f3b1e074544cf3a81634a881`；`zram.ko` `49,400` B，`sha256=6a4135a75d8216c04f7c63de009a77d05801dadc32674bf25a8ce50d6f9568ce`）
- **`pearl_modules_starlight_ksu.zip`**：`15,405,754` B（`sha256=5b8a51dceddbf58e15160c25153adf811a0e2cd1e216c4c608f437df48ee4fc7`）

---

## 致谢与开源协议
- 本项目遵循 GNU General Public License v2.0（`GPL-2.0`）协议开源。
- 上游基础源码来自 [`Xiaomi-MT6896-OSS/android_kernel_xiaomi_mt6895`](https://github.com/Xiaomi-MT6896-OSS/android_kernel_xiaomi_mt6895) 及 XagaForge 贡献者。
- NTFS3 驱动移植自上游 Linux 主线 / Paragon Software。
- 感谢 KernelSU / KernelSU-Next 提供的 LKM 生态支持。
