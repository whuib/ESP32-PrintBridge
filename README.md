![PrintBridge 项目示意](assets/overview.svg)

# PrintBridge · ESP32-S3 无线打印（原生 1200 × 600 HD 提速增强版）

没有无线功能的 USB 老打印机，也可以从手机和电脑直接无线打印。本项目在 ESP32-S3 上完成局域网发现、栅格处理、JBIG 压缩和 USB 传输，无需常开电脑、无需拆机焊接或画 PCB。

> **本仓库说明**：基于上游 [DWCD-Bingo/ESP32-PrintBridge](https://github.com/DWCD-Bingo/ESP32-PrintBridge)（V2.4.1 / V2.4.2）二次开发与深度性能优化，当前版本 **V2.4.13**。**本次全部改进与真机验证均仅针对 HP LaserJet 1020 Plus（`03F0:2B17`）**（同驱动路径的 HP 1020 / 1018 / 1022 尚未做真机出纸验证）。重点解决了原版在 iPhone AirPrint 上打印 PDF 模糊发粗的问题，实现 **HP 1020 Plus 硬件满血 1200 × 600 dpi 原生无损输出**，并通过 **全链路无损加速**（双核流水线、内部 SRAM 热状态、JBIG 热循环重写、Mac 1200×1200 快速缩采样、双缓冲 USB 与多页异步队列）将处理速度提升 **~41–44%**，同时支持本分支独立自签网页 OTA 与空白 ESP32-S3 端到端保姆级安装文档。

> **许可提示**：未经授权，禁止商业使用当前 `main` 分支中受 [PolyForm Noncommercial 1.0.0](LICENSE) 约束的项目自有代码。上游发布的 [V2.4.2](https://github.com/DWCD-Bingo/ESP32-PrintBridge/releases/tag/v2.4.2) 及更早版本仍按原 GPL 条款授权；第三方组件保留各自许可，详见[来源与致谢](NOTICE.md)。请勿冒充官方销售或虚构作者授权。

[下载预编译固件（Releases）](https://github.com/whuib/ESP32-PrintBridge/releases) · [本分支改进与性能对比](#本分支相对原版-v241-的核心改进与性能对比) · [从零安装与打印指南](docs/INSTALL.md) · [已有 2.4.x 有线升级](docs/AIRPRINT1200.md) · [支持的打印机](compatibility/README.md) · [构建与测试](docs/DEVELOPMENT.md)

---

## 本分支相对原版 V2.4.1 的核心改进与性能对比

### 1. 一览对比：原版 V2.4.1 vs 本分支 V2.4.12（ESP32-S3 + HP LaserJet 1020 Plus 实测）

| 对比维度 | 原版 V2.4.1（上游基线） | V2.4.11（仅改原生高清） | **本分支 V2.4.12（高清 + 6 项无损提速）** |
|---|---|---|---|
| **AirPrint 声明分辨率** | `RS300`（300 dpi） | `RS1200`（1200 dpi） | **`RS1200`（1200 dpi）**（兼容 600 / 300 dpi） |
| **iPhone 实际有效采样** | `300 × 300 dpi`（2480×3507，2×2 放大） | `1200 × 600 dpi` | **`1200 × 600 dpi`（纵向跑满 600，横向 1200 亚像素）** |
| **输出 ZjStream 规格** | `4960 × 7016`（`bpp=1`，约 3480 万点） | `9536 × 6824`（`bpp=2`，约 6507 万点） | **`9536 × 6824`（`bpp=2`，与 Linux CUPS `foo2zjs` 逐字节一致）** |
| **物理边距对齐** | `5.00 mm`（版心偏窄） | `4.07 mm`（贴合 4.064 mm 物理边界） | **`4.07 mm`（与官方/CUPS 版心宽度一致）** |
| **Bonjour TXT 规范与缓存** | `txtvers=1` 逆序落在末尾；易锁死 300 dpi | 修正 `txtvers=1` 首位 + 独立 `/ipp/hd` | **修正 `txtvers=1` 首位 + 独立 `hp1020-hd.local.:631/ipp/hd`** |
| **单页平均转换耗时 `convert_ms`** | ~2.87–3.16 秒/页 *(仅 300 dpi 糊版)* | ~6.41–6.68 秒/页 *(6 页 40.07 s)* | **`3.77 秒/页`** *(4 页 15.07 s，较 V2.4.11 提速 **~41–44%**)* |
| **USB 传输与多页并发** | 4 KiB 单包同步串行，队列深度 1 | 4 KiB 单包同步串行，队列深度 1（~620 ms/页） | **双缓冲 `2 × 8 KiB` 流水线 + 深度 2 多页异步队列（与编码并行重叠）** |
| **CPU 调度与编译优化** | 单核串行 + 全局 `-Og` + 每 32 行 `vTaskDelay(1)` | 单核串行 + 全局 `-Og` | **Core 0/Core 1 双核 128 槽无锁流水线 + 全局 `-O2` + 50 ms 动态让出** |
| **网络与 IPP 并发** | 2 worker / 17 KB TCP 窗口 / 4 KiB 缓冲 / 128 MiB 上限 | 4 worker / 17 KB TCP 窗口 / 512 MiB 上限 | **4 worker / 32 KB TCP 窗口 + SACK + Core Locking / 16 KiB 缓冲 / 512 MiB 上限** |
| **实机内存稳定性** | — | 峰值 `internalMinKB ≈ 98 KB` | **峰值 `internalMinKB = 60 KB`，PSRAM `8058 KB`（零泄漏、零断线）** |
| **实际出纸画质** | PDF 小字发虚、曲线锯齿、字重偏粗（墨量 +25%） | 媲美 Mac AirPrint / Linux CUPS | **媲美 Mac AirPrint / Linux CUPS（100% 逐字节无损）** |

> **核心结论**：在输出有效像素量达到原版输入的 **7.5 倍**、压缩数据量增至 **2.3 倍** 的原生 `1200 × 600 dpi` 高清模式下，经过本分支 6 项全链路无损优化后，单页平均转换时间压到了 **`3.77 秒`**——**仅比原版模糊的 300 dpi 慢约 0.7 秒**，且多页打印时 USB 传输与下一页编码并行重叠，兼顾了**最高清晰度、极速响应与 `60 KB` 峰值内部 RAM 安全余量**。

---

### 2. 本分支四大核心贡献

#### ① 彻底定位并根治 iPhone AirPrint 打印 PDF 发糊发粗（画质媲美 Mac / CUPS）

经抓包、离线逐像素比对与真机 `/state` 诊断，定位出原版 V2.4.1 清晰度不如 Linux CUPS / Mac 的**三层叠加根因**并逐一修复：

1. **突破 300 dpi 上限**：原版 V2.4.1 仅声明 `RS300`，收到 `2480 × 3507` 后做 2×2 放大，细字发虚且笔画偏粗；同时实测发现 iOS 在 `RS600` 下会成对重复扫描行（有效仅 `600 × 300 dpi`），**唯有声明 `RS1200` 才能让 iPhone 输出完整 `1200 × 600 dpi` 有效点阵**。
2. **原生 1200 × 600 dpi ZjStream 无损直出**：在 [main/drivers/hp1020/raster.c](main/drivers/hp1020/raster.c) 实现精确裁切 HP 1020 四边 `4.064 mm` 不可打印区的原生 `9536 × 6824`（`ZJI_VIDEO_BPP = 2`）编码，与 OpenPrinting `foo2zjs -z1 -P -L0 -u192x96 -l192x96` 头及编码**逐字节一致**；iPhone 成对行 1:1 无损映射，真 1200×1200 输入在纵向保边 2 合 1，同时兼容 600 / 300 dpi 旧队列。
3. **修复 ESP-IDF mDNS TXT 逆序 bug 与 iOS 缓存锁死**：修复 [main/ipp.c](main/ipp.c) 中 `mdns_service_add` 链表头插导致 `txtvers=1` 落在末尾的问题（恢复 Bonjour Printing 规范 §9.2.1 首位）；在单端口 `631` 下提供独立 AirPrint 入口 **`HP LaserJet 1020 Plus HD`**（`hp1020-hd.local.:631/ipp/hd` + 全新 UUID），彻底绕开 iOS PrintKit 对旧端点的 300 dpi 长期缓存，同时保留 `/ipp/print` 兼容既有 Mac 队列。

#### ② 6 项全链路无损速度优化（ZjStream 逐字节零改动，提速 ~41–44%）

1. **核心状态驻留内部 SRAM**：将瓶颈核心 `Page`（~8.4 KiB，含 JBIG 概率表与双行缓冲）迁入内部 SRAM，消除 PSRAM 缓存抖动；非瓶颈的 Core 0 解码缓冲保留在 PSRAM，确保峰值仍有 `60 KB` 内部 RAM 余量。
2. **JBIG 算术编码热循环重写**：在 [main/drivers/hp1020/jbig_ar.c](main/drivers/hp1020/jbig_ar.c) 实现 `jbig_encode_line()`，将 QM 状态寄存器化、内联 MPS 快速路径、移除逐像素 `assert()` 与函数指针回调、加入 32-bit 跳零与 `dirty_mask` 空白行免拷贝/免 `memcmp`，并将每 32 行固定 `vTaskDelay(1)`（每页白睡 213 ms）改为每 50 ms 动态让出。
3. **前端解包与抖动加速**：新增 `body_some` + 8 KiB 缓冲读消除每字节间接调用；URF 空白行与裁切边距零拷贝快速跳过；`dither_row` 增加 8 像素全白/全黑快速路径。
4. **全局 `-O2` + 网络与 USB 吞吐调优**：[sdkconfig.defaults](sdkconfig.defaults) 开启 `CONFIG_COMPILER_OPTIMIZATION_PERF`、32 KB TCP 窗口、SACK 与 TCPIP Core Locking；IPP 连接缓冲扩至 16 KiB；[main/printer.c](main/printer.c) 升级为**双缓冲 `2 × 8 KiB` 流水线 USB Bulk OUT**，消除帧间空等。
5. **Core 0 / Core 1 双核无锁流水线**：IPP 接收/URF 解包/抖动运行在 Core 0，JBIG 算术编码独占 Core 1，通过 128 槽无锁 SPSC 环形队列并行执行。
6. **多页异步 USB 发送队列**：USB 队列深度扩至 2，每页编码完成后按精确字节数异步入队，多页打印时 USB 发送与下一页编码完全重叠，任务末尾通过 `printer_wait_idle()` 统一确认落纸状态。

#### ③ 可观测性与协议加固

- `/state` 新增轻量 `lastJob`（`dpi`、`outBpp`、`zjsBytes`），随时核验客户端真实发送的分辨率与无损位深；
- 并发 IPP worker 扩至 4 个（连接结构放 PSRAM）、流式请求上限扩至 `512 MiB`、USB 等待上限延长至 `30 s`。

#### ④ 完整自动化回归测试与小白开箱文档

- **自动化回归与内存安全验证**：新增 [tests/native600.py](tests/native600.py) 覆盖 600 / 1200×600 斜线、灰度、裁切边界、前瞻与 `foo2zjs` 逐字节校验，全量测试集（`bash tests/check.sh`）与 ASan+UBSan（`-Wall -Werror`）零警告通过。
- **端到端开箱文档**：全新编写 [docs/INSTALL.md](docs/INSTALL.md)（从一块空白 ESP32-S3 编译烧录 → 热点配网 → HP 1020 启动固件 → 硬件接线 → **macOS 添加打印机** → **iPhone AirPrint 高清打印** → 常见排坑），并同步更新 [docs/AIRPRINT1200.md](docs/AIRPRINT1200.md) 供已有 2.4.x 开发板直接覆盖 `0x10000` 升级。

---

## 快速开始（免编译直接刷机 / 源码编译）

- **免编译直接下载预编译固件**：前往本仓库 **[GitHub Releases](https://github.com/whuib/ESP32-PrintBridge/releases)**（由 GitHub Actions 使用官方 `espressif/idf:v5.5.3` 自动编译产出并附带 `SHA256SUMS.txt`）：
  - **全新空白 ESP32-S3 N16R8**：下载最新版 `PrintBridge-vX.Y.Z-factory.bin` 烧录到 **`0x0`**（或下载完整安装包 `PrintBridge-vX.Y.Z.zip` 运行 `tools/install.py --mode new`），详见 **[从零安装与打印完整指南（docs/INSTALL.md）](docs/INSTALL.md)**；
  - **已装标准 PrintBridge 2.4.x（`factory` 分区）**：下载最新版 `PrintBridge-vX.Y.Z-app.bin` 仅刷写 **`0x10000`**，完整保留原 Wi-Fi 与 HP 1020 启动固件，详见 **[有线更新与验证（docs/AIRPRINT1200.md）](docs/AIRPRINT1200.md)**；
  - **网页无线 OTA（自 V2.4.13 起支持）**：V2.4.13 已切换为本分支独立公钥（`main/release.pem`）与默认更新源（`whuib/ESP32-PrintBridge`）。**首次升级到 V2.4.13 必须先 USB 有线烧录一次以更换公钥**；之后只要仓库配置了 `OTA_SIGNING_KEY` 发布带签名的 `.ota` 包，即可在板子网页直接点「在线检查更新」或手动上传 `.ota` 完成无线升级（注意：`v2.4.12` 及更早版本未适配自签 OTA，请勿在旧版网页点击在线检查更新）。

默认热点为 `HP1020-Setup`，热点密码和网页访问码均为 `12345678`。所有设备共用默认凭据，仅限可信局域网使用，请勿向公网开放设备。HP 插件和打印机启动文件不随固件分发。

---

## 支持的打印机

| 设备 | 结论 |
|---|---|
| HP LaserJet 1020 Plus · 03F0:2B17 | **本分支唯一真机实测目标机型（V2.4.12 已验证）**：iPhone AirPrint 1200×600 原生高清（单页约 3.77 s、连续多页异步打印）、macOS 与网页出纸 |
| HP LaserJet 1020 · 03F0:2B17 | 共用驱动路径，但普通版未做本分支独立真机验证 |
| HP LaserJet 1018 · 03F0:4117 | 上游实验性适配，未做本分支 1200×600 真机验证 |
| HP LaserJet 1022 / 1022n / 1022nw · 03F0:2C17 / 2D17 / 3017 | 上游实验性适配，未做本分支 1200×600 真机验证 |
| 其他品牌或型号 | 仅尝试读取 USB 信息，不发送 1020 打印数据 |

当前驱动支持 A4 黑白单面（1 份）。系统打印使用 IPP（AirPrint / IPP Everywhere），接收 URF / PWG Raster。网页支持单份 PDF 整份、指定页码范围、当前页，以及多张 JPEG、PNG 批量打印。暂不支持扫描、彩色、自动双面或公网远程打印。

## 架构与目录结构

```mermaid
flowchart LR
    A["iPhone / Mac"] -->|"AirPrint / IPP 1200dpi"| B["Core 0: 32KB TCP + 缓冲流读"]
    B --> C["Core 0: URF 解包 + 空白跳过 + 快速抖动"]
    C -->|"128 槽无锁环形队列"| D["Core 1: 内部 SRAM JBIG 算术编码"]
    E["网页 PDF / 图片"] --> F["浏览器生成打印数据"]
    D -->|"深度 2 多页异步队列"| G["双缓冲 2x8KiB USB Bulk"]
    F --> G
    G --> H["HP LaserJet 1020 Plus"]
```

| 目录 | 说明 |
|---|---|
| `main/` | 网络、IPP/AirPrint 服务（`ipp.c`）、双缓冲异步 USB 主机（`printer.c`）、诊断网页 |
| `main/drivers/hp1020/` | 原生 1200×600 双核栅格管线（`raster.c`）、加速 JBIG 编码（`jbig_ar.c`）、启动文件存储 |
| `compatibility/` | 人工可读与机器可读的打印机适配记录 |
| `tools/` | 离线安装助手、串口安装、发布打包 |
| `tests/` | USB 标识解析、网页检查、IPP、600/1200×600 编码回归（`native600.py`）与 `foo2zjs` 校验 |
| `docs/` | [从零安装与打印指南](docs/INSTALL.md)、[1200×600 更新与验证](docs/AIRPRINT1200.md)、[开发与测试](docs/DEVELOPMENT.md) |

## 上游原版发行链接（V2.4.2）

如需上游未经修改的预编译发行包，可前往上游 Release（注意：上游 V2.4.1 / V2.4.2 为 300 dpi 版本，不包含本分支的 1200×600 与双核提速优化）：

- [上游项目主页 DWCD-Bingo/ESP32-PrintBridge](https://github.com/DWCD-Bingo/ESP32-PrintBridge) · [V2.4.2 Release](https://github.com/DWCD-Bingo/ESP32-PrintBridge/releases/tag/v2.4.2) · [固件羊 V2.4.1 · C9KRM3](https://easyhey.com/share/C9KRM3)

## 许可与使用限制

项目自有代码采用 [PolyForm Noncommercial License 1.0.0](LICENSE)，**仅限非商业使用**：

- 允许：个人使用、家庭打印、学习研究、实验与业余项目等非商业用途，可免费使用、修改和分发；
- 禁止：任何商业用途，包括但不限于销售或预装销售本固件及修改版、付费分发、收费安装或维护服务，以及作为商业产品或服务的一部分；
- 再分发时请随附 LICENSE 与 NOTICE.md。

第三方组件（JBIG-KIT、hp1020-macos-driver 衍生文件、PDF.js、tinf、qrcode-generator、ESP-IDF、mDNS）保留各自原许可，详见[来源与致谢](NOTICE.md)。已发布的 V2.4.2 及更早版本仍按 GPL-2.0-or-later 授权。

## 致谢上游作者 · ☕ 请导演 BINGO 喝杯咖啡

本项目基于导演 BINGO 的开源项目 [ESP32-PrintBridge](https://github.com/DWCD-Bingo/ESP32-PrintBridge) 演进而来，感谢原作者完成 ESP32-S3 USB 主机、配网门户、网页打印与 OTA 基础设施。如果你喜欢这个项目，欢迎支持原作者继续适配更多老打印机：

<img src="assets/bingo-wechat.jpg" alt="导演 BINGO 的微信赞赏码" width="260">
