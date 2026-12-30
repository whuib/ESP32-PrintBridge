# 版本记录

## 2.4.16 · 新增轻量 TCP 9100 Raw ZjStream 透传（支持 Windows 7 官方驱动直打）

- 在 `main/ipp.c` 与 `main/printer.c` 新增轻量 TCP `9100` 端口（Raw / AppSocket / HP JetDirect）流式透传任务：
  - 按 `16 KiB` PSRAM 分块直接流式送往 USB 打印机双缓冲 Bulk OUT（不将整份多页作业缓存在内存），完整支持 Windows 7 等未内置 Microsoft IPP Class Driver 的旧系统安装 HP LaserJet 1020 官方驱动直接打印（原生 1200×600 ZjStream，零板端转码开销）；
  - 首包接收前不抢占打印机锁，兼容 Windows「Standard TCP/IP 端口」添加时的 0 字节端口探测，并校验 `ESC`（PJL/PCL）或 `JZJZ` 头过滤非打印探测流量；
  - 复用 `ipp.c` 的 `lock` / `busy` 互斥锁，确保与 AirPrint、网页打印和 OTA 升级完全互不冲突；
  - 在 `tests/native600.py` 新增 TCP `9100` 回归测试（覆盖 0 字节探测、非法 HTTP 流量拒绝、分片头与跨 16 KiB 多块 PJL/ZjStream 逐字节透传），并在 `README.md` 与 `docs/INSTALL.md` 补充 Windows 7 配置步骤。

## 2.4.15 · 内部 SRAM 位平面行环加速（Mac / iPhone 满速零停顿连打）与 1200×600 PWG 支持

- 重写 1200 dpi 解码与纵向合并热路径（`main/drivers/hp1020/raster.c`），在输出 ZjStream 逐字节完全一致（零画质损失）且无需改动任何 Mac/iPhone 设置的前提下，彻底消除 macOS AirPrint 连续多页打印时的页间停顿：
  - 引入 3 槽零拷贝位平面行环 `HdSlot`（`uint32_t blk[298] + gry[298]`，3 槽共 `7.0 KiB` 连同 `4 KiB` 流读缓冲一起驻留内部 SRAM，`sizeof(Decode) = 12.6 KiB`），彻底消除整行 `pending`/`deferred` `memcpy`、`memcmp` 及 >99.5% 黑白像素的 PSRAM 读写；仅对真正灰阶像素（`1..254`）按需读写 PSRAM `gpx[]`；
  - `read_row_1200_gray8` 边解边按 `HD_CLIP_X` 裁切、懒跳过白边并追踪 32 像素字跨度 `[w_lo, w_hi)`；
  - `flush_deferred_hd` 对纯黑白像素采用 2 条 32-bit 位运算 **`out = a | (b & ~n)`** 一次并行处理 32 像素（仅对稀疏灰阶位按 `__builtin_clz` 精确执行 `reduce_vertical` + `dither4`），纯黑白重复行免重复抖动；
  - 实机 4 页论文 PDF 实测：Mac AirPrint（真 `1200×1200` URF）单页转换耗时由 v2.4.13 的 **`8.42 秒/页`** 骤降至 **`3.24 秒/页`**（提速 **`2.60×`**），iPhone AirPrint 由 **`3.77 秒/页`** 降至 **`2.70 秒/页`**，两者均显著快于 HP 1020 Plus 约 `4.3 秒/页` 机械节拍，实现连续多页全程零停顿满速出纸，峰值内存 `internalMinKB = 44–51 KB`。
- 新增原生非对称 `1200 × 600 dpi` PWG Raster（`image/pwg-raster`，支持 `sgray_8`、`black_1`、`srgb_8`）直出支持，跳过纵向 2 合 1 直接编码原生 1200×600 ZjStream，并补充 `tests/make.c` 与 `tests/native600.py` 逐字节与边界回归测试；不影响现有 AirPrint 广播属性。

## 2.4.13 · Mac 1200×1200 快速路径优化与本分支自签网页 OTA 支持

- 优化 `main/drivers/hp1020/raster.c` 的 `flush_deferred()`：为相邻行全白、全黑或逐像素相等的 8 像素块增加快速路径，避免不必要的 `next` 前瞻读取与逐像素 `reduce_vertical()` 分支，加速 macOS AirPrint（真 1200 × 1200 逐行抗锯齿输入）连续多页转换，输出 ZjStream 逐字节保持完全一致。
- 切换本分支独立自签网页 OTA 体系：更新 `main/release.pem` 为本仓库独立 ECDSA P-256 公钥，将默认在线检查源 `OTA_DEFAULT_URL` 与网页提示切换至 `whuib/ESP32-PrintBridge` Releases；`tools/package_release.py` 与 `.github/workflows/release.yml` 支持可选 `OTA_SIGNING_KEY` Secret 自动签发并发布 `PrintBridge-vX.Y.Z.ota`。首次升级到 V2.4.13 须通过 USB 有线烧录更换公钥，之后版本可直接网页 OTA 无线升级。

## 2.4.12 · 无损打印速度优化与从零安装指南

- 在 ZjStream 输出与原版及 `foo2zjs` 逐字节完全一致（零画质损失）的前提下，完成 6 项全链路提速，实机 1200 × 600 dpi 单页平均转换耗时由约 6.4–6.7 秒降至约 3.7 秒：
  - 核心 JBIG 编码状态 `Page`（~8.4 KiB）迁入内部 SRAM，非瓶颈的解码缓冲保留在 PSRAM 以兼顾内存安全余量；
  - `jbig_ar.c` 新增 `jbig_encode_line()`，将 QM 算术编码状态寄存器化、内联 MPS 快速路径、移除逐像素 `assert()` 与函数指针回调、加入 32-bit 跳零与空白行免拷贝/免比较，并以 50 ms 时间让出替代每 32 行固定 `vTaskDelay(1)`；
  - 新增 8 KiB 缓冲流读（`body_some`）、URF 空白行与裁切边距跳过、`dither_row` 8 像素全白/全黑快速路径；
  - 全局开启 `-O2`（`CONFIG_COMPILER_OPTIMIZATION_PERF`）、32 KB TCP 窗口、SACK 与 TCPIP Core Locking，扩大 IPP 连接读缓冲至 16 KiB，并将 USB Bulk OUT 升级为双缓冲 `2 × 8 KiB` 流水线传输；
  - Core 0（网络接收、URF 解包与抖动）与 Core 1（独占 JBIG 算术编码）经 128 槽无锁环形队列并行流水；
  - USB 打印队列扩至深度 2，多页任务按精确字节数异步入队并与下一页编码并行重叠，任务末尾统一等待落纸确认。
- 新增 [docs/INSTALL.md](docs/INSTALL.md)：完整涵盖从空白 ESP32-S3 编译烧录、配网、写入 HP 1020 官方启动固件，到 macOS 添加打印机与 iPhone AirPrint 高清打印的全流程指南。

## 2.4.11 · AirPrint 原生 1200 × 600 dpi（未发布）

- AirPrint / IPP 声明 `RS1200`、`1200dpi` 与 `4.07 mm` 物理边距，解决原版 300 dpi 输出及 iOS 在 600 dpi 下纵向减半采样导致的 PDF 模糊与字重偏粗问题。
- 1200 dpi 输入直接输出 HP 1020 / 1018 / 1022 原生 1200 × 600 dpi ZjStream（裁切四边 4.064 mm 物理不可打印区，有效点阵 9536 × 6824，`ZJI_VIDEO_BPP = 2`，与 `foo2zjs -z1 -P -L0 -u192x96 -l192x96` 头及编码逐字节一致）；iPhone 成对重复行 1:1 无损映射，真 1200 × 1200 输入仅在纵向保边 2 合 1；保留 600 与 300 dpi 兼容路径。
- 修复 ESP-IDF `mdns_service_add` 逆序插入导致 `txtvers=1` 不在 TXT 首位的规范问题；在单端口 `631` 下使用独立 AirPrint 广播名 `HP LaserJet 1020 Plus HD`、主机名 `hp1020-hd.local.`、路径 `rp=ipp/hd` 与新 UUID 避免命中旧版 300 dpi 缓存，同时继续兼容 `/ipp/print` 既有队列。
- 扩展流式 IPP 请求上限至 512 MiB、USB 提交等待至 30 秒、IPP 并发工作任务至 4 个（连接缓冲位于 PSRAM），并在 `/state` 增加轻量 `lastJob`（`dpi`、`outBpp`、`zjsBytes`）及完整回归测试。

## 许可变更（未发布）

- 项目自有代码自本变更起改用 PolyForm Noncommercial License 1.0.0：允许个人、学习、研究等非商业用途，禁止任何商业用途。已发布的 2.4.2 及更早版本仍为 GPL-2.0-or-later。第三方组件（JBIG-KIT、hp1020-macos-driver 衍生文件、PDF.js、tinf、qrcode-generator、ESP-IDF、mDNS）保留原许可，详见 LICENSE 与 NOTICE.md。

## 2.4.2 · 可选更新

- 管理页底部新增「☕ 支持作者」。点击后才从开发板加载微信赞赏码，不依赖外网，不自动弹出，不在打印纸上添加内容。
- 打印功能、驱动和网络配置与 2.4.1 相同。赞赏完全自愿。

## 2.4.1 · 首个公开正式版

- ESP32-S3 通过 USB 连接打印机，支持 IPP 系统打印、网页多页 PDF、指定页码和多图批量打印。
- 局域网和设备热点均支持网页上传签名 .ota，保留访问码、签名、摘要、芯片、工程名和版本校验。打印和启动期间暂停升级。
- 支持在线更新、启动自检和失败回退。驱动支持按机型选择、后台获取和 USB 重连。HP 1018、1022 系列为实验性适配。

# 内测记录

## 2.4.0 · 本地试用

- 安装工具在擦除前下载并校验可选文件。保留统一热点密码和管理码。更换家庭网络失败时尝试回到旧网络。
- 已启动的打印机重连时跳过启动文件，按 USB 型号广播。1018 与 1022 系列仍需实机验证。
- 后台下载支持取消，切换型号时重新确认许可。USB 使用独立文件副本，释放旧缓存。
- 网页隔离打印与预览数据，逐页核对任务编号。OTA 核对目标版本和启动确认状态，发布工具核对各镜像内容。

- 热点配网新增 Captive Portal：连接 HP1020-Setup 后由板端 DNS（UDP 53）应答全部域名，未匹配的 HTTP GET 请求跳转到 192.168.4.1 配网首页；诊断项新增 portalDns。
- 局域网内可直接修改 Wi-Fi 配置（/wifi 不再仅限热点），配网成功页显示局域网地址与 hp1020-s3.local。
- 浏览器记住访问码（localStorage），支持 `#k=访问码` 链接自动登录；配网成功页展示含访问码的二维码，手机扫码直达。
- 配网页驱动区块新增「同意厂商插件许可，联网后自动获取官方驱动」勾选：保存 Wi-Fi 时随 `auto` 字段写入 NVS，联网后后台自动下载校验并启用，状态在诊断区显示（pending/fetching/done/error）。
- 网页打印支持多页：单 PDF 全部页或多张图片按页批量打印，可填页码范围（如 1-3,5），逐页等待上一页 USB 传输完成再继续，可中途停止后续页面。

## 2.3.1 · 试用补丁

- 修复诊断面板在页面工具函数之前运行而导致无法登录的问题。请勿使用 2.2.0 / 2.3.0 的初始镜像。
- 新增嵌入网页运行测试，覆盖登录、Wi-Fi 扫描与保存、文件导入、诊断导出、未适配设备和升级权限。

## 2.3.0 · 试用

- 继承 2.2。新增 factory + 两个 OTA 槽位、签名文件验证、打印互斥、启动自检和失败回退路径。
- 打印机移除后尝试释放 USB 接口并重新枚举，保留 Wi-Fi。DHCP 超时后主动重连，显示断线与重试计数。
- 首次迁移需要有线更新分区表。未实机验证 OTA、断电恢复及热插拔。

## 2.2.0 · 试用

- 为提交后的状态查询短时保留 HTTP 连接，减少提交后立即查询时空响应的问题。
- 读取 VID:PID、USB 接口与 IEEE 1284 品牌、型号、指令集。未适配设备只识别。
- 显示复位原因、USB 阶段、Wi-Fi 原因码、运行时间及可用内存，可导出诊断 JSON。
- 公开构建改用每板独立口令，支持用户自行导入 HP 运行文件。仅就绪时广播队列。
- 保留 V2.1 的 USB 拔出后重启行为。

## 2.1 · 内部基线

HP LaserJet 1020 Plus 已有网页、macOS、iOS 和 Android 出纸记录。内部版本含设备配置及打印机运行数据，不公开分发。
