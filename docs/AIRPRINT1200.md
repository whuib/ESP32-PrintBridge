# PrintBridge 2.4.15 · AirPrint 原生 1200 × 600 dpi 与无损提速版

## 成像与协议要点

1. **解决 iPhone 打印发糊的三层根因**：
   - 原版 V2.4.1 / V2.4.2 仅声明 `RS300`（300 dpi），ESP32 将 300 dpi 2×2 放大为 600 × 600 输出；
   - iOS 在 `RS600` 下仍会成对重复扫描行（有效仅 600 × 300 dpi），只有声明 `RS1200` 才输出完整 **1200 × 600 dpi** 有效采样；
   - ESP-IDF `mdns_service_add` 逆序插入 TXT 记录导致 `txtvers=1` 不在首位，且 iOS PrintKit 会按旧主机名与路径（`hp1020-s3.local.:631/ipp/print`）长期缓存原版 300 dpi 能力。
2. **精简实现**：
   - **原生 1200 × 600 dpi ZjStream 输出**：直接裁切 HP 1020 四边 4.064 mm 物理不可打印区（有效点阵 `9536 × 6824`、`ZJI_VIDEO_BPP = 2`、`ZJI_VIDEO_X = 4768`、`BIH xd = 9600`），与 OpenPrinting `foo2zjs -z1 -P -L0 -u192x96 -l192x96` 头及编码逐字节一致；iPhone 成对重复行与非对称 `1200 × 600` PWG Raster 均 1:1 直出，真 `1200 × 1200` 输入仅在纵向做保边 2 合 1；实机消融对比确认无需额外字重收边算法。
   - **规范 Bonjour 与独立 AirPrint 入口**：单端口 `631`，修正 `txtvers=1` 位于 TXT 首位，广播名称 `HP LaserJet 1020 Plus HD`、独立主机名 `hp1020-hd.local.`、资源路径 `rp=ipp/hd` 与 `4.07 mm` 物理边距，避免与旧版 300 dpi 缓存冲突；同时 `631` 端口继续接受 `/ipp/print` 与 `/` 以兼容既有 Mac 队列与旧 600/300 dpi 客户端。
   - **双核无损提速与高分辨率传输**：Core 0 采用内部 SRAM 位平面 3 槽零拷贝行环（`blk[298] + gry[298]` 共 7.0 KiB）与 `4 KiB` 流读缓冲、边解边裁切、懒跳白边以及 32 像素并行位运算纵向合并 `a | (b & ~n)`（99.5% 黑白像素零 PSRAM 读写，仅稀疏灰阶按需读写 PSRAM），Core 1 独占 JBIG 算术编码（寄存器化热循环、32-bit 跳零、核心 `Page` 驻留内部 SRAM），双核经 128 槽无锁环形队列并行；全局 `-O2`、32 KB TCP 窗口、双缓冲 `2 × 8 KiB` USB Bulk 与深度 2 多页异步发送队列；4 个并发 IPP worker、512 MiB 流式请求上限、30 秒 USB 提交超时；`/state` 保留轻量 `lastJob`（`dpi`、`outBpp`、`zjsBytes`）。

核心内部 SRAM 占用约 21 KiB（`Page` 8.4 KiB + `Decode` 12.6 KiB 含 3 槽位平面行环与 4 KiB 读缓冲），PSRAM 侧灰阶回退表与环形队列约 200 KiB、压缩暂存区 5600 KiB；实机峰值内部可用内存 `44–51 KB`，Mac `3.24 s/页`、iPhone `2.70 s/页` 均快于 HP 1020 约 `4.3 s/页` 机械节拍。

## 有线更新适用范围

> 如果你手上是**空白 ESP32-S3 开发板**需要从零安装（免编译或自行编译）、配网及配置 macOS / iPhone 打印，请直接阅读 [从零安装与打印完整指南](INSTALL.md)，不要仅烧录 `0x10000`。
>
> **关于网页 OTA**：自 **V2.4.13** 起，本分支已切换为独立签名公钥（`main/release.pem`）与默认更新源（`whuib/ESP32-PrintBridge`）。**首次升级到 V2.4.13 须先通过 USB 有线覆盖 `0x10000` 更换公钥**；升级后若 Release 附带签名 `.ota` 包，后续版本可直接通过网页「在线检查更新」或手动上传 `.ota` 无线升级（注意：一旦通过网页 OTA 切入 `ota_0`/`ota_1` 分区运行，后续请继续使用网页 OTA 或整板烧录，勿再单独覆写 `0x10000` 的 `factory` 分区）。

仅限已装标准 PrintBridge 2.4.x 的 ESP32-S3 N16R8，且未启用 Flash 加密或硬件安全启动。先在管理网页「固件升级」区域查看当前运行分区，切勿清空整板或写入 `0x0`：

- **若当前分区为 `factory`**：从本仓库 [GitHub Releases](https://github.com/whuib/ESP32-PrintBridge/releases) 下载 `PrintBridge-vX.Y.Z-app.bin`（或使用本地编译的 `build/hp1020lan.bin`），仅写入 `0x10000`：

```sh
python3 -m esptool --chip esp32s3 --port PORT --baud 115200 \
  --before default_reset --after hard_reset \
  write_flash --flash_mode dio --flash_freq 80m --flash_size 16MB \
  0x10000 PrintBridge-vX.Y.Z-app.bin
```

- **若当前分区为 `ota_0` 或 `ota_1`**（例如原为 V2.4.1 经上游网页 OTA 升至 V2.4.2）：下载并解压 `PrintBridge-vX.Y.Z.zip`，同时写入 `0x10000` 和 `0x507000`（重置启动槽回到 `factory`）：

```sh
python3 -m esptool --chip esp32s3 --port PORT --baud 115200 \
  --before default_reset --after hard_reset \
  write_flash --flash_mode dio --flash_freq 80m --flash_size 16MB \
  0x10000 images/app.bin 0x507000 images/ota_data_initial.bin
```

以上两种方式均会完整保留 Wi-Fi 配置（NVS `0x500000`）与 HP 1020 启动文件（`hpdata` `0x410000`）。

## 核验命令

```sh
# 1. 软件与协议全量回归
bash tests/check.sh

# 2. 只读核验设备 Bonjour TXT 顺序与 IPP 能力
dns-sd -L "HP LaserJet 1020 Plus HD" _ipp._tcp local.
ipptool -tv ipp://BOARD_IP:631/ipp/hd /usr/share/cups/ipptool/get-printer-attributes.test \
  | grep -E 'printer-uri-supported|printer-name|urf-supported|printer-resolution-default|media-left-margin-supported'
```
