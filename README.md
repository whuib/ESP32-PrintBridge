![PrintBridge 项目示意](assets/overview.svg)

# PrintBridge · ESP32-S3 无线打印（HP 1020 Plus 1200×600 HD 提速版）

用一块 ESP32-S3 N16R8 给没有无线功能的 USB 老打印机加上 Wi-Fi 与 AirPrint，无需常开电脑、无需拆机焊接。

> **本分支说明**：基于上游 [DWCD-Bingo/ESP32-PrintBridge](https://github.com/DWCD-Bingo/ESP32-PrintBridge)（V2.4.1 / V2.4.2）二次开发，当前版本 **V2.4.16**。**全部改进与实机验证均仅针对 HP LaserJet 1020 Plus（`03F0:2B17`）**（同驱动路径的 HP 1020 / 1018 / 1022 未做本分支真机出纸验证）。
>
> **许可提示**：当前 `main` 分支自有代码受 [PolyForm Noncommercial 1.0.0](LICENSE) 约束，**仅限个人/学习/研究等非商业用途**；第三方组件保留原许可（见 [NOTICE.md](NOTICE.md)），上游 V2.4.2 及更早版本仍按 GPL 授权。

[下载预编译固件（Releases）](https://github.com/whuib/ESP32-PrintBridge/releases) · [核心改进](#相比上游原版的核心改进) · [Release 免编译安装](#使用-release-预编译固件安装免编译) · [从上游 V2.4.2 切换教程](#已装上游-v242-如何切换到本版本) · [从零图文详版指南](docs/INSTALL.md)

---

## 相比上游原版的核心改进

| 对比项 | 上游原版 V2.4.1 / V2.4.2 | **本分支 V2.4.16（HP 1020 Plus 实测）** |
|---|---|---|
| **有效清晰度与边距** | `300 dpi`（2×2 放大），小字发虚偏粗，5 mm 边距 | **原生 `1200 × 600 dpi`**（`9536×6824`、`bpp=2`，7.5× 有效采样，与 Linux CUPS `foo2zjs` 逐字节一致，4.07 mm 物理边距） |
| **单页转换与连续多页** | ~3.0 秒/页 *(仅 300 dpi)*；纯 1200×600 初版 ~6.5 秒/页 | **iPhone `2.70 秒/页`、Mac `3.24 秒/页`**（快过 HP 1020 4.3 秒/页 机械节拍，**两端连续多页零停顿满速出纸**） |
| **多端兼容与协议** | 仅 631 IPP（mDNS 逆序易锁 300 dpi）+ 80 网页 | 修正 TXT 规范 + 独立入口 **`HP LaserJet 1020 Plus HD`**（`631 /ipp/hd`，兼容 `/ipp/print` 与 `1200×600` PWG）+ **TCP `9100` Raw 直通**（支持 Windows 7 等系统装 HP 官方驱动直打） |
| **升级与内存稳定性** | 仅支持上游签名 OTA | **本分支独立自签 `.ota`（支持网页在线一键升级，A/B 双槽实测通过）**；峰值内部内存 `44–51 KB`、PSRAM `8058 KB` 零泄漏 |

**核心改动速览**（完整排查与技术细节见 [docs/AIRPRINT1200.md](docs/AIRPRINT1200.md) 与 [CHANGELOG.md](CHANGELOG.md)）：
- **画质根治**：声明 `RS1200` 绕过原版 300 dpi 上限及 iOS 在 `RS600` 下纵向减半采样的问题，无损直出原生 1200 × 600 ZjStream（同时兼容原生 `1200×600` PWG Raster）；修复 ESP-IDF mDNS TXT 逆序 bug，并在 `/state` 增加 `lastJob` 分辨率诊断。
- **双核无损提速**：Core 0 采用内部 SRAM 位平面 3 槽零拷贝行环（`blk + gry` 仅 7 KiB，99.5% 黑白像素零 PSRAM 读写）、32 像素并行位运算纵向合并 `a | (b & ~n)` 与边解边裁切，将 Mac 真 1200×1200 URF 单页转换从 `8.42 秒` 压至 `3.24 秒`（`2.60×`）、iPhone 压至 `2.70 秒`；Core 1 将核心 `Page` 驻留内部 SRAM 并寄存器化 JBIG 热循环 + 32-bit 跳零，经 128 槽无锁队列并行。
- **TCP 9100 Raw 透传**：新增轻量 `9100` 端口（AppSocket / JetDirect）按 `16 KiB` 流式直通 USB，支持 Windows 7 等无内置 IPP Class Driver 的系统直接配合 HP 1020 官方驱动打印（与 IPP/网页/OTA 共享互斥锁）。
- **吞吐与并发**：开启全局 `-O2`、32 KB TCP 窗口 + SACK + Core Locking、4 并发 IPP worker、双缓冲 `2 × 8 KiB` USB Bulk 与深度 2 多页异步队列。
- **自动化发布与测试**：新增 `foo2zjs` 逐字节、`1200×600` PWG 与 TCP `9100` 回归测试（[tests/native600.py](tests/native600.py)）与 GitHub Actions 自动编译、自签 `.ota` 及 Release 发布。

---

## 使用 Release 预编译固件安装（免编译）

所有预编译固件均由 GitHub Actions 使用官方 `espressif/idf:v5.5.3` 容器自动编译并附带 `SHA256SUMS.txt`，前往 **[GitHub Releases](https://github.com/whuib/ESP32-PrintBridge/releases)** 下载对应文件即可：

| Release 文件 | 适用场景 | 烧录地址 / 方式 |
|---|---|---|
| `PrintBridge-v2.4.16-factory.bin` | **全新空白 ESP32-S3 N16R8**（单文件整板合并镜像） | 擦除后写入 **`0x0`** |
| `PrintBridge-v2.4.16-app.bin` | **已装上游 V2.4.x（运行在 `factory` 分区）** | 仅覆写 **`0x10000`**（保留 Wi-Fi 和驱动） |
| `PrintBridge-v2.4.16.zip` | 完整离线包（含 `images/`、`ota_data_initial.bin`、`tools/install.py`） | 脚本安装，或从 `ota_0`/`ota_1` 无损迁移 |
| `PrintBridge-v2.4.16.ota` | **已运行本分支 V2.4.13+ 的开发板** | 网页「固件升级」直接无线更新 |

### 场景一：空白 ESP32-S3 N16R8 从零安装（3 步出纸）

> 硬件要求：**ESP32-S3 N16R8**（16 MB Flash + 8 MB 八线 PSRAM，双 Type-C 口），烧录时断开打印机，数据线插 **`UART / COM` 口**。更详细的接线、macOS / Windows / iPhone 添加打印机与排坑步骤请看 **[docs/INSTALL.md](docs/INSTALL.md)**。

1. **下载并烧录 `PrintBridge-v2.4.16-factory.bin` 到 `0x0`**（二选一）：
   - **浏览器免命令行（最简单）**：Chrome / Edge 打开官方 [ESP Tool Web](https://espressif.github.io/esptool-js/) → `Connect` 连接串口 → 点 `Erase Flash` → 选择 **`PrintBridge-v2.4.16-factory.bin`**、地址填 **`0x0`** → 点 `Program`；烧完关闭网页短按 `RST`。
   - **命令行 `esptool`**（`PORT` 替换为实际串口，如 macOS `/dev/cu.usbserial-XXXX` 或 Windows `COM5`）：
     ```bash
     python3 -m pip install esptool==4.14.0
     python3 -m esptool --chip esp32s3 --port PORT --baud 460800 erase_flash
     python3 -m esptool --chip esp32s3 --port PORT --baud 460800 \
       --before default_reset --after hard_reset \
       write_flash --flash_mode dio --flash_freq 80m --flash_size 16MB \
       0x0 PrintBridge-v2.4.16-factory.bin
     ```
2. **配网并一键写入 HP 1020 官方启动固件**：
   - 手机或电脑连板子热点 **`HP1020-Setup`**（热点密码与网页访问码均为 **`12345678`**），浏览器打开 **`http://192.168.4.1/`** 登录，连接你家的 **2.4 GHz Wi-Fi** 并记下局域网 IP；
   - 切回家庭 Wi-Fi，打开 **`http://hp1020-hd.local/`**（或局域网 IP），在「下载打印机官方驱动」选 **HP LaserJet 1020 / 1020 Plus** 点「下载官方驱动并启用」（只需做一次，不随固件打包）。
3. **接打印机并打印**：
   - `UART` 口接 5 V 独立电源，**原生 `USB / OTG` 口**经 OTG 转接线连 HP 1020 Plus，打印机通电装纸，等待首次加载固件约 **42 秒**至网页显示 **「已就绪」**；
   - **iPhone**：任意文档点分享 → 打印 → 选择 **`HP LaserJet 1020 Plus HD`**（A4、单面、1 份）；
   - **macOS**：系统设置 → 打印机与扫描仪 → 添加 → 选 Bonjour 发现的 **`HP LaserJet 1020 Plus HD`**（使用 **`AirPrint`**）；
   - **Windows 7 / 10 / 11**：Win10/11 可直接用 IPP（`http://板子IP:631/ipp/hd`）；**Win7** 可添加 Standard TCP/IP 端口（**Raw、端口 `9100`、关闭 SNMP 与双向支持**）并安装 HP LaserJet 1020 官方 Windows 驱动直接打印（详见 [docs/INSTALL.md](docs/INSTALL.md)）。

---

## 已装上游 V2.4.2 如何切换到本版本

> **适用范围**：上游原版 V2.4.1 / V2.4.2 均适用。由于上游固件内置原作者公钥，**无法直接在上游网页上传本分支的 `.ota`**，首次切换必须通过开发板 **`UART / COM` 口** USB 有线刷入一次本分支固件（更换为本分支公钥）；**刷完之后，未来升级就全部支持网页一键无线 OTA 了！**

### 第 1 步：在网页确认当前运行分区
先正常打开当前开发板管理网页，展开底部的「**固件升级**」，查看第一行文字里的分区名：
- 显示 **`factory`** → 看下方**情况 A**；
- 显示 **`ota_0` 或 `ota_1`**（常见于从 V2.4.1 经上游网页 OTA 升到 V2.4.2）→ 看下方**情况 B**。

### 第 2 步：有线刷入 V2.4.16（完整保留原 Wi-Fi 和 HP 1020 启动固件）

断开打印机，用数据线把开发板 **`UART / COM` 口**连到电脑，按当前分区执行对应命令（**切勿执行 `erase_flash`**，传输不稳时保持 `--baud 115200`）：

- **情况 A：当前在 `factory` 分区**（下载 Release 中的 **`PrintBridge-v2.4.16-app.bin`**）：
  ```bash
  python3 -m esptool --chip esp32s3 --port PORT --baud 115200 \
    --before default_reset --after hard_reset \
    write_flash --flash_mode dio --flash_freq 80m --flash_size 16MB \
    0x10000 PrintBridge-v2.4.16-app.bin
  ```
  *(也可在 [ESP Tool Web](https://espressif.github.io/esptool-js/) 中连接串口，**不要点 Erase**，地址填 `0x10000` 选择 `PrintBridge-v2.4.16-app.bin` 点 `Program`。)*

- **情况 B：当前在 `ota_0` 或 `ota_1` 分区**（下载并解压 Release 中的 **`PrintBridge-v2.4.16.zip`**，进入解压目录执行）：
  ```bash
  # 同时写入应用分区 (0x10000) 并重置启动槽回 factory (0x507000)，不碰 Wi-Fi (0x500000) 与 HP 驱动 (0x410000)
  python3 -m esptool --chip esp32s3 --port PORT --baud 115200 \
    --before default_reset --after hard_reset \
    write_flash --flash_mode dio --flash_freq 80m --flash_size 16MB \
    0x10000 images/app.bin 0x507000 images/ota_data_initial.bin
  ```
  *(如果不在意重新配网，也可以直接按「场景一」用 `PrintBridge-v2.4.16-factory.bin` 擦除后整板刷 `0x0`。)*

### 第 3 步：核验并切换手机 / Mac 打印机入口
1. 刷完重启接回打印机，浏览器打开 **`http://hp1020-hd.local/`**（或原局域网 IP），确认顶部显示 **`V2.4.16`** 且打印机状态为 **「已就绪」**（原有 Wi-Fi 和 HP 1020 启动固件均已自动保留）。
2. **务必切换打印入口**：在 iPhone 与 macOS 打印时改选新出现的 **`HP LaserJet 1020 Plus HD`**，并删除旧的 `HP LaserJet 1020 Plus` 队列，避免 iOS 继续命中旧版 300 dpi 缓存。
3. **后续无线升级**：从 V2.4.13 起，在管理网页「固件升级」直接点击 **「在线检查更新」**（或手动上传本仓库 Release 的 `.ota` 文件）即可无线更新到新版本。

---

## 支持的打印机

| 设备 | 结论 |
|---|---|
| HP LaserJet 1020 Plus · 03F0:2B17 | **本分支唯一真机实测目标机型（V2.4.16）**：iPhone / macOS AirPrint 原生 1200×600 高清满速连打、TCP 9100 直通与网页出纸 |
| HP LaserJet 1020 · 03F0:2B17 | 共用驱动路径，普通版未做本分支独立真机验证 |
| HP LaserJet 1018 · 03F0:4117 | 上游实验性适配，未做本分支 1200×600 真机验证 |
| HP LaserJet 1022 / 1022n / 1022nw · 03F0:2C17 / 2D17 / 3017 | 上游实验性适配，未做本分支 1200×600 真机验证 |
| 其他品牌或型号 | 仅尝试读取 USB 信息，不发送 1020 打印数据 |

当前驱动支持 A4 黑白单面（IPP 限制单次 1 份，macOS 多份会自动展开）；网页支持单份 PDF 整份、页码范围及多图批量打印。仅限可信局域网，请勿向公网开放设备。

## 架构与文档导航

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

- [从零安装与 macOS / iPhone 打印完整指南](docs/INSTALL.md) · [成像原理与技术验证](docs/AIRPRINT1200.md) · [源码构建与测试](docs/DEVELOPMENT.md) · [版本记录](CHANGELOG.md) · [兼容表](compatibility/README.md) · [安全说明](SECURITY.md)

## 上游项目与致谢

本项目基于导演 BINGO 的开源项目 [DWCD-Bingo/ESP32-PrintBridge](https://github.com/DWCD-Bingo/ESP32-PrintBridge)（[V2.4.2 Release](https://github.com/DWCD-Bingo/ESP32-PrintBridge/releases/tag/v2.4.2)）二次开发，感谢原作者完成 ESP32-S3 USB 主机、配网门户、网页打印与 OTA 基础设施。

项目自有代码采用 [PolyForm Noncommercial License 1.0.0](LICENSE)（仅限非商业使用），再分发请随附 LICENSE 与 [NOTICE.md](NOTICE.md)。欢迎支持原作者继续适配更多老打印机：

<img src="assets/bingo-wechat.jpg" alt="导演 BINGO 的微信赞赏码" width="260">
