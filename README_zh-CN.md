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
- **ARM64 运行态说明**：`/sys/kernel/mm/lru_gen/enabled` 在 ARM64 下的满血掩码为 `0x0003`（`LRU_GEN_NONLEAF_YOUNG` 仅 x86_64 硬件支持），建议搭配 `/sys/kernel/mm/lru_gen/min_ttl_ms=1000` 启用防抖动保护。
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

### 6. 安全加固、容器、CAKE、SquashFS 与 ZRAM 多算法重压缩（`arch/arm64/configs/vendor/starlight/hardening_container_zram.fragment`）
- **`io_uring` sysctl 控制开关（移植自 Linux 6.6）**：保持 `CONFIG_IO_URING=y`，新增 `kernel.io_uring_disabled`（默认 **`2`** 全局禁用，root 可通过 `proc_dointvec_minmax` 在 `0..2` 双向切换）和 `kernel.io_uring_group`（默认 **`-1`**，范围 `-1..INT_MAX`）。
- **安全加固默认项**：`CONFIG_BPF_UNPRIV_DEFAULT_OFF=y`（`kernel.unprivileged_bpf_disabled=2`）、`CONFIG_SECURITY_YAMA=y`（`kernel.yama.ptrace_scope=1`）。
  - *注记*：Android 16 启动期 AOSP `netbpfload` 会按需将运行态 `kernel.unprivileged_bpf_disabled` 调整为 `0`，以供 `system_server`/`network_stack` 访问 `/sys/fs/bpf` map（属于系统正常行为，请勿强行覆写回 `2`）。
- **原生 Linux 容器（不含 `USER_NS`）**：启用 `SYSVIPC`、`POSIX_MQUEUE`、`PID_NS`、`IPC_NS`、`CGROUP_PIDS`、`CGROUP_DEVICE`、`CFS_BANDWIDTH`、`BRIDGE_NETFILTER`、`MACVLAN`、`IPVLAN`；显式保持 `USER_NS`、`KVM`、`MPTCP`、`VSOCKETS` 关闭。
- **网络与 SquashFS**：启用 `CONFIG_NET_SCH_CAKE=y`（按需选用，默认调度器仍为 `fq` + BBRv3），并内置 `CONFIG_SQUASHFS=y`（含 `ZSTD`、`LZ4`、`XZ`）。
- **ZRAM 回写、内存追踪与 `CONFIG_ZRAM_MULTI_COMP`（移植自 Linux `v6.6.80`）**：
  - 新增 `/sys/block/zramX/recomp_algorithm`（RW，`algo=<name> [priority=<1..3>]`）和 `/sys/block/zramX/recompress`（WO，`type=idle|huge|huge_idle [threshold=<bytes>] [algo=<name>] [priority=<1..3>]`），配合 `writeback` / `writeback_limit` / `writeback_limit_enable`。
  - 主流与所有次级重压缩 `"zstd"` 流均复用原生 `PAGE_SIZE` `lib/zstd` 1.5.2 后端（`zram.zstd_level`，`1–22`，默认 `3`，`0644`）。
  - `mm_stat` 新增第 9 列 `huge_pages_since`（对齐 v6.6.80，第 1–8 列不变）；`debugfs block_state` 新增 `r`（已重压缩）与 `n`（`ZRAM_RECOMP_SKIP`）。
  - 用法示例（`lz4` 主流 + `zstd` 空闲页二次重压缩）：
    ```sh
    swapoff /dev/block/zram0 && echo 1 > /sys/block/zram0/reset
    echo lz4 > /sys/block/zram0/comp_algorithm
    echo "algo=zstd priority=1" > /sys/block/zram0/recomp_algorithm
    echo 4G > /sys/block/zram0/disksize
    mkswap /dev/block/zram0 && swapon /dev/block/zram0
    echo all > /sys/block/zram0/idle
    echo "type=idle algo=zstd priority=1" > /sys/block/zram0/recompress
    ```

### 7. 其他特性与修复
- **内置文件系统支持（`fs_ntfs3_btrfs.fragment`）**：向后移植 Paragon NTFS3 读写驱动（`fs/ntfs3/`）并内置 Btrfs 文件系统支持（含 POSIX ACL 与 UTF-8 NLS）。
- **F2FS `inline_xattr_slab` 初始化修复（`fs/f2fs/super.c`、`fs/f2fs/xattr.c`，提交 `9de97d178`）**：在 `init_f2fs_fs()` / `exit_f2fs_fs()` 及错误回滚路径中补齐 `f2fs_init_xattr_cache()` 与 `f2fs_destroy_xattr_cache()` 调用，修复 `5.10.276` LTS 合并后全局 `inline_xattr_slab` 为 `NULL` 导致挂载 F2FS `/data` 首次 `xattr` 查询空指针 panic 的问题。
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
- `hardening_container_zram.fragment`：启用 `BPF_UNPRIV_DEFAULT_OFF`、`SECURITY_YAMA`、不含 `USER_NS` 的原生容器支持（保持 `USER_NS`/`KVM`/`MPTCP`/`VSOCKETS` 关闭）、`NET_SCH_CAKE`、内置 `SQUASHFS`（`ZSTD`/`LZ4`/`XZ`）及 `ZRAM_WRITEBACK`/`ZRAM_MEMORY_TRACKING`/`ZRAM_MULTI_COMP`。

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
  arch/arm64/configs/vendor/starlight/perf_mglru_fq.fragment \
  arch/arm64/configs/vendor/starlight/hardening_container_zram.fragment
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
sysctl net.ipv4.tcp_congestion_control net.core.default_qdisc \
  kernel.io_uring_disabled kernel.io_uring_group \
  kernel.unprivileged_bpf_disabled kernel.yama.ptrace_scope
getprop persist.sys.fuse.passthrough.enable
```

### 4. 最新三分区构建产物摘要（`5.10.276-Starlight-Neko-Meow`，提交 `9de97d178`，6 片段）
- **实机验收摘要**：已在 Redmi Note 12T Pro（`pearl` / Android 16 AviumUI）实机开机通过，`f2fs_xattr_entry` slab、`io_uring_disabled=2`、`yama ptrace_scope=1`、`MGLRU 0x0003`、`ZRAM Multi-Comp (lz4+zstd)` 与 `bbr+fq` 均实测生效。
- **模块**：树内剥离模块共 **409** 个 `.ko`（`vermagic=5.10.276-Starlight-Neko-Meow SMP preempt mod_unload aarch64`）；`vendor_boot` 替换 **181** 个一阶段 `.ko`（含新 `mt6895.dtb`，`327,280` B）；`vendor_dlkm` 收录 **409** 个 `.ko` + 4 个元数据文件（`modules.load` 共 **175** 项，**0** 缺失；`fsck.ext4 -n` 校验干净：`431/17408 files, 14321/17408 blocks`）。
- **`Image.gz`**：`15,350,573` B（`sha256=e7d2528930886f883dbb6cac0fca1db7c49314bb68a796f37492a3e6807f68e4`）
- **`boot_pearl_starlight_clean.img`**：`18,243,584` B（`sha256=c4a23c3656f90ce6a9becad5aa7fbaffaff58d017557129191408661c0fa5267`）
- **`boot_pearl_starlight_ksu_lkm.img`**：`18,722,816` B（`sha256=2e23576dde899b46d648e94890bb51bc9cdf8116ea75921b92eee4c56dfc88f3`；`kernelsu.ko` `v3.3.2` / `fdd2012b` / `KSU_VERSION=32767`，`330,176` B，`sha256=2cf04a08520cf4373191a90ce3a6f289624b0182374b7165d295bb773cf8520d`）
- **`vendor_boot_pearl_starlight.img`**：`27,541,504` B（`sha256=4167970a006a7ba58a6edec769a505f81d02ca579e7fb58e8246fc9f0934e9bb`）
- **`vendor_dlkm_pearl_starlight.img`**：`71,303,168` B / `68 MiB` ext2/ext4 镜像（`sha256=5f4bd2f96497f0f4cc63103cad14b7729038ceb61c3583ce47a90a9bf13ab6f9`；`zram.ko` `76,416` B，`sha256=a882c401bc9631d7fc35fef5758add688d779fa589845817785531db1a66ac4c`）
- **`pearl_modules_starlight_ksu.zip`**：`15,414,074` B（`sha256=2a45c59bbc1bbdbd9076c2e9fb6acfcd1afb316a1fa59a5558a79ea1612ffaa0`）

---

## 致谢与开源协议
- 本项目遵循 GNU General Public License v2.0（`GPL-2.0`）协议开源。
- 上游基础源码来自 [`Xiaomi-MT6896-OSS/android_kernel_xiaomi_mt6895`](https://github.com/Xiaomi-MT6896-OSS/android_kernel_xiaomi_mt6895) 及 XagaForge 贡献者。
- NTFS3 驱动移植自上游 Linux 主线 / Paragon Software。
- 感谢 KernelSU / KernelSU-Next 提供的 LKM 生态支持。
