# 从零开始：用空白 ESP32-S3 给 HP LaserJet 1020 加上无线打印（V2.4.16）

本文档介绍如何从一块**全新的空白 ESP32-S3 开发板**出发，编译并烧录本仓库固件，完成配网与 HP LaserJet 1020 / 1020 Plus 驱动准备，并在 **macOS** 和 **iPhone** 上通过 AirPrint 输出原生 **1200 × 600 dpi** 高清文档。

> 如果你的开发板**已经装过 PrintBridge V2.4.x** 且运行在 `factory` 分区，只需有线覆盖 `0x10000` 应用分区即可保留 Wi-Fi 和打印机启动固件，请直接看 [AIRPRINT1200.md](AIRPRINT1200.md)。

---

## 一、开始前准备

### 1. 硬件清单

| 项目 | 要求与说明 |
|---|---|
| **开发板** | **ESP32-S3 N16R8**（16 MB Flash + 8 MB 八线 Octal PSRAM），带独立 `UART / COM` 口与原生 `USB / OTG` 口。<br>普通 ESP32、ESP32-C3、ESP32-S2 或无 PSRAM / 非 16 MB Flash 板型**无法使用**。 |
| **打印机** | HP LaserJet 1020 Plus / 1020（USB VID:PID 为 `03F0:2B17`），装好 A4 纸并接独立电源。 |
| **数据与转接线** | ① 1 根**可传数据**的 USB 线（烧录 + 给板子 `UART` 口独立供电）；<br>② 1 根 **USB-C 转 USB-A OTG 主机转接线** + HP 1020 原装 USB-A 转 USB-B 打印线（或直接用 USB-C OTG 转 USB-B 打印线）。 |
| **独立供电** | 稳定的 5 V 电源（如手机充电头）接入开发板 `UART / 供电` 口。请按板卡说明确认原生 `USB / OTG` 口是否已输出 5 V VBUS（部分开发板需短接板载 OTG/VBUS 焊盘），切勿将两路 5 V 电源直接并接。 |

### 2. 网络与开发环境

- **家庭 Wi-Fi**：需 **2.4 GHz** 频段（WPA2 / WPA3 个人版，密码 8–63 字节），关闭路由器「AP 隔离 / 访客隔离」，允许局域网设备互通与 mDNS（UDP 5353）。建议家庭局域网网段避开 `192.168.4.0/24`（开发板配网热点网段）。
- **编译环境（从本仓库源码构建）**：电脑已安装 **ESP-IDF 5.5.3**（并激活对应的 Python 环境）与 Git。
- **安全边界**：本固件使用明文 HTTP / IPP，仅限**可信家庭/办公局域网**使用，请勿将 80 或 631 端口映射到公网。

---

## 二、获取并烧录固件到空白 ESP32-S3

你可以**直接下载 GitHub Releases 预编译固件（推荐，免装 ESP-IDF）**，也可以从本仓库源码自行编译。

> **关于网页 OTA 升级**：自 **V2.4.13** 起，本分支已切换为独立签名公钥与本仓库更新源（`whuib/ESP32-PrintBridge`）。空白板或从旧版（含上游 V2.4.x / 本分支 V2.4.12）**首次安装 V2.4.13 必须先用 USB 有线烧录**；之后只要 Release 附带签名 `.ota` 包，就可以直接在设备网页点击「在线检查更新」或手动上传 `.ota` 无线升级。

### 方式一：免编译，直接下载 GitHub Releases 固件烧录（推荐小白）

1. 打开本仓库的 [GitHub Releases](https://github.com/whuib/ESP32-PrintBridge/releases)，下载最新版本的 **`PrintBridge-vX.Y.Z-factory.bin`**（或完整包 **`PrintBridge-vX.Y.Z.zip`**），可对照 `SHA256SUMS.txt` 核对文件校验值。
2. **断开打印机**，用可传数据的 USB 线把开发板的 **`UART / COM` 口**（勿插原生 USB OTG 口）接到电脑。
3. 选择以下任一种烧录方式：
   - **浏览器免命令行烧录（最简单）**：用电脑 Chrome / Edge 打开 Espressif 官方网页烧录工具 [ESP Tool Web](https://espressif.github.io/esptool-js/)，点击 Connect 连接开发板串口，先点 `Erase Flash` 清空空白板，然后添加文件 **`PrintBridge-vX.Y.Z-factory.bin`**、烧录地址填 **`0x0`**，点击 `Program` 等待完成。
   - **命令行 `esptool` 一条命令烧录**（`PORT` 替换为实际串口号，macOS 用 `ls /dev/cu.*` 查看，Windows 在设备管理器查看 `COMx`）：
     ```bash
     python3 -m pip install esptool==4.14.0
     python3 -m esptool --chip esp32s3 --port PORT --baud 460800 erase_flash
     python3 -m esptool --chip esp32s3 --port PORT --baud 460800 \
       --before default_reset --after hard_reset \
       write_flash --flash_mode dio --flash_freq 80m --flash_size 16MB \
       0x0 PrintBridge-vX.Y.Z-factory.bin
     ```
   - **或解压 `PrintBridge-vX.Y.Z.zip` 使用交互安装脚本**：
     ```bash
     python3 tools/install.py --mode new --port PORT
     ```

烧录完成后关闭占用串口的网页或终端，短按一次开发板 `RST / EN` 键等待启动（约 10 秒后热点与服务就绪），然后直接跳到 **[第三步：配网并连接家庭 Wi-Fi](#三配网并连接家庭-wi-fi)**。

---

### 方式二：从本仓库源码自行编译并烧录

#### 1. 构建固件

激活 ESP-IDF 5.5.3 环境后，在仓库根目录执行：

```bash
# 1. 打包内嵌网页（main/web.gz）
python package.py

# 2. 编译 ESP32-S3 固件（保留仓库自带的 sdkconfig 与 dependencies.lock）
idf.py -DIDF_TARGET=esp32s3 build
```

编译成功后，`build/` 目录下会生成 4 个空白板必需的镜像文件：

- `build/bootloader/bootloader.bin`（`0x0`）
- `build/partition_table/partition-table.bin`（`0x8000`）
- `build/ota_data_initial.bin`（`0x507000`）
- `build/hp1020lan.bin`（`0x10000`）

#### 2. 连接开发板并确认串口号

**先不要接打印机**，用数据线把开发板的 **`UART / COM` 口**（不要插错成原生 USB OTG 口）连接到电脑，查看串口名：

- **macOS**：拔插前后对比 `ls /dev/cu.*`（常见如 `/dev/cu.usbserial-XXXX` 或 `/dev/cu.wchusbserialXXXX`）
- **Linux**：`ls /dev/ttyUSB* /dev/ttyACM*`
- **Windows**：在「设备管理器 → 端口 (COM 和 LPT)」查看 `COMx`

#### 3. 擦除并完整烧录（仅空白板 / 全新安装）

以下命令中的 `PORT` 请替换为上一步查到的实际串口号：

**使用 `idf.py`（自动按 `build/flash_args` 写入全部分区）**

```bash
idf.py -p PORT -b 460800 erase-flash
idf.py -p PORT -b 460800 flash
```

**或直接使用 `esptool` 显式烧录 4 个分区**

```bash
python -m esptool --chip esp32s3 --port PORT --baud 460800 erase_flash

python -m esptool --chip esp32s3 --port PORT --baud 460800 \
  --before default_reset --after hard_reset \
  write_flash --flash_mode dio --flash_freq 80m --flash_size 16MB \
  0x0 build/bootloader/bootloader.bin \
  0x8000 build/partition_table/partition-table.bin \
  0x507000 build/ota_data_initial.bin \
  0x10000 build/hp1020lan.bin
```

> **烧录小贴士**：
> - 如果传输不稳定或校验失败，把 `--baud 460800` 降为 `--baud 115200` 重试。
> - 如果提示无法进入下载模式，**按住 `BOOT` 键 → 短按一次 `RST / EN` → 松开 `BOOT` 键**，再执行烧录命令。
> - 切勿把 `hp1020lan.bin`（或 `-app.bin`）直接写到 `0x0`，写入 `0x0` 必须使用 `-factory.bin`。
> - 烧录完成后关闭占用串口的终端，等待开发板自动复位启动（约 10 秒后热点与服务就绪）。

---

## 三、配网并连接家庭 Wi-Fi

默认热点与访问凭证（定义见 [main/diagnostics.h](../main/diagnostics.h)）：

| 项目 | 默认值 |
|---|---|
| 配网热点名称 | `HP1020-Setup` |
| 热点密码 | `12345678` |
| 网页访问码 | `12345678` |

*(如果你修改源码取消了固定凭据，可用 Chrome / Edge 打开仓库中的 [tools/setup.html](../tools/setup.html) 读取串口，或以 115200 波特率查看开机日志中的 `PRINTBRIDGE <热点名> <热点密码> <访问码>` 行。)*

1. 用手机或电脑连接 Wi-Fi **`HP1020-Setup`**（密码 `12345678`）；若系统提示“无互联网连接”，选择**保持连接**。
2. 热点开启了 Captive Portal，通常会弹出配网页；若未弹出，手动在浏览器打开 **`http://192.168.4.1/`**（确保输入 `http://` 而非 `https://`，并暂时关闭代理）。
3. 输入网页访问码 **`12345678`** 登录管理页。
4. 展开「**连接家里的 Wi-Fi → 选择或更换网络**」，点击「**重扫**」，选择你家的 **2.4 GHz Wi-Fi**（或手动输入名称），填写密码。
5. **可选（最省事）**：先在下方「下载打印机官方驱动」中选好 **惠普 HP → LaserJet 1020 / 1020 Plus**，此时配网框下方会出现「同意厂商插件许可，联网后自动获取……」复选框，勾选它可在连网后自动完成驱动准备。
6. 点击「**保存并连接**」，等待顶部状态条变绿显示「**已连接**」并给出**局域网 IP**（例如 `http://192.168.1.80/`，网页也会生成带访问码的二维码）。
7. 记下局域网 IP，把手机或电脑切回**家庭 Wi-Fi**。之后可通过 **`http://板子IP/`** 或 **`http://hp1020-hd.local/`** 访问管理页。

> **强烈建议**：在路由器后台为该 ESP32 绑定**静态 DHCP 地址（IP 与 MAC 绑定）**，后续无论是看网页状态还是手动配置 IPP 队列都不会因为 IP 变动失效。
>
> *(注：网页界面文字提示里可能仍显示 `hp1020-s3.local`，但 V2.4.11 及以上版本实际广播的 mDNS 主机名为 **`hp1020-hd.local`**。)*

---

## 四、一次性写入 HP 1020 官方启动固件

HP LaserJet 1020 / 1020 Plus 机身内不保存运行固件，每次断电重启后需要主机向其发送 `128,999` 字节的官方启动文件（`hp_laserjet_1020.fw`）才能开始打印。因许可限制，本仓库不随固件分发该文件；你只需通过下面任一方式写入一次，开发板会永久保存在 Flash 的 `hpdata` 分区（`0x410000`），以后打印机每次通电都会自动下发。

### 方式 A：板子联网一键获取（推荐）

1. 在家庭 Wi-Fi 下打开开发板管理页（`http://hp1020-hd.local/` 或 `http://板子IP/`）并登录。
2. 在「**下载打印机官方驱动**」区域选择 **惠普 HP → LaserJet 1020 / 1020 Plus**（若已接好打印机则会自动匹配）。
3. 阅读并确认符合 [HP 插件许可说明](https://developers.hp.com/hp-linux-imaging-and-printing/binary_plugin.html) 后，点击「**下载官方驱动并启用**」。
4. 等待弹窗完成下载、解压与 SHA-256 校验，提示「官方驱动已就绪」即可。

### 方式 B：离线手动导入（开发板无法访问外网时）

1. 在联网电脑上用 Chrome / Edge 访问 OpenPrinting 下载原始插件文件：
   `https://www.openprinting.org/download/printdriver/auxfiles/HP/plugins/hp_laserjet_1020.plugin`
   （请**保留原始 `.plugin` 文件**，不要手动解压或运行；如果你已有原始的 `hp_laserjet_1020.fw` 也可直接使用。）
2. 电脑连接开发板热点 **`HP1020-Setup`**，浏览器打开 **`http://192.168.4.1/`**（出于安全限制，手动上传仅在板子热点下开放）。
3. 在「下载打印机官方驱动」中选择 **惠普 HP → LaserJet 1020 / 1020 Plus**，选择下载好的 `.plugin` 或 `.fw` 文件，点击「**校验并保存官方驱动**」。

---

## 五、连接 HP 1020 并完成首次出纸自检

### 1. 硬件接线

```text
5V 独立电源 ──▶ ESP32-S3 [UART / 供电口]
                 ESP32-S3 [原生 USB / OTG 口] ──▶ OTG 转接线 ──▶ USB-B 线 ──▶ HP 1020（独立插电开机）
Mac / iPhone ──▶ 家庭 Wi-Fi（与 ESP32 同一局域网）
```

> **不要插错口**：`UART / COM` 口只能用于烧录和供电，无法控制打印机；HP 1020 必须通过 OTG 转接线接到开发板的**原生 `USB / OTG` 口**。

### 2. 等待冷启动与网页测试页

1. 给 HP 1020 装好 A4 纸并打开电源开关。
2. 开发板检测到 `03F0:2B17` 后会自动向打印机发送启动固件，**首次冷启动约需等待 42 秒**（期间打印机会响动并闪灯，属于正常加载固件过程）。
3. 刷新管理页（`http://hp1020-hd.local/` 或 `http://板子IP/`），等待顶部状态变为 **「已就绪」**。展开「设备识别与启动诊断」应能看到：
   - `USB ID`：`03F0:2B17`
   - 状态：`驱动已匹配 · 已存官方驱动 hp1020`
4. 在管理页「**网页打印**」区先点「**预览测试页**」，再点「**打印当前页**」，确认打印机正常出纸。

> **重要**：开发板**只有在打印机进入「已就绪」状态后才会开启 Bonjour / AirPrint 广播**。请务必先看到网页显示「已就绪」，再进行下面的 macOS 和 iPhone 配置。

---

## 六、macOS 添加打印机

本固件通过标准 **AirPrint / IPP Everywhere**（端口 `631`、路径 `/ipp/hd`，同时兼容 `/ipp/print`）提供无驱打印，**无需在 macOS 上安装任何 HP 驱动或 `foo2zjs`**。

### 方法 1：Bonjour / AirPrint 自动添加（推荐）

1. 确保 Mac 与 ESP32 连在同一家庭局域网，且开发板网页显示打印机 **「已就绪」**。
2. 打开 **系统设置（System Settings）→ 打印机与扫描仪（Printers & Scanners）**。
3. 点击 **添加打印机、扫描仪或传真机…（Add Printer, Scanner, or Fax...）**。
4. 在弹出窗口顶部选择 **默认（Default）** 标签页，等待几秒，在列表中找到并选中：
   - 名称：**`HP LaserJet 1020 Plus HD`**
   - 种类：**`Bonjour`**
5. 确认窗口底部「**使用（Use）**」栏自动变为 **`AirPrint`**（**不要**手动改成通用 PostScript 或旧版 HP 驱动，否则发送的不是 URF / PWG Raster 会打印失败）。
6. 点击 **添加（Add）** 即可完成。

### 方法 2：按 IP / 域名手动添加（Bonjour 搜索不到或偏好固定地址时）

1. 打开 **系统设置 → 打印机与扫描仪 → 添加打印机、扫描仪或传真机…**。
2. 顶部切换到 **IP**（地球图标）标签页，按如下填写：
   - **地址（Address）**：填 `hp1020-hd.local` 或开发板的局域网静态 IP（如 `192.168.1.80`）
   - **协议（Protocol）**：选择 **`互联网打印协议 - IPP（Internet Printing Protocol - IPP）`**
   - **队列（Queue）**：填 **`/ipp/hd`**（也可填 `/ipp/print`）
   - **名称（Name）**：自定义，例如 `HP LaserJet 1020 Plus HD`
   - **使用（Use）**：等待自动识别或手动选择 **`AirPrint`**
3. 点击 **添加（Add）** 完成。

### 方法 3：终端命令行一键添加（可选）

```bash
lpadmin -p HP1020_HD -E -v ipp://hp1020-hd.local:631/ipp/hd -m everywhere
```

### macOS 打印注意事项

- **纸张与打印选项**：在打印面板中保持纸张为 **A4**、关闭双面打印（**单面**）、份数为 **1 份**（固件 IPP 端强制校验 `A4 / one-sided / copies=1`，其他值会被拒绝）。
- **清理旧队列**：如果这台 Mac 以前添加过旧版固件（V2.4.1 / V2.4.2）的 `HP LaserJet 1020 Plus`，建议删除旧队列，统一使用新的 `HP LaserJet 1020 Plus HD` 以获得原生 1200 × 600 dpi 清晰度。

---

## 七、iPhone / iPad 开始打印

iPhone / iPad 直接使用系统原生 **AirPrint**，**无需安装任何 App 或插件**，并且会以 **1200 × 600 dpi** 原生精度输出（实测清晰度与字重可媲美 macOS AirPrint）。

### 1. AirPrint 打印步骤

1. 确认 iPhone 与 ESP32 在**同一个家庭 Wi-Fi** 下（无需区分 2.4 GHz 或 5 GHz，只要路由器处于同一局域网且未开启 AP 隔离即可），且打印机已开机、开发板处于「已就绪」状态。
2. 打开要打印的 PDF、网页或照片（如「文件」App、微信文档预览、Safari、照片等）。
3. 点击 **分享** 图标（方框向上箭头）→ 向下滑动找到并点击 **打印（Print）**。
4. 点击「**打印机（Printer）**」栏，在列表中选择 **`HP LaserJet 1020 Plus HD`**。
   - *如果之前用过旧版固件且列表里还残留不带 `HD` 的 `HP LaserJet 1020 Plus`，请忽略旧条目，务必选择 **`HP LaserJet 1020 Plus HD`**。*
5. 核对打印选项：
   - **份数**：保持 **`1 份`**（选择多份会被固件拒收）；
   - **纸张大小**：**`A4`**；
   - **双面打印**：关闭；
   - **范围**：全部页面或自行勾选需要打印的页码。
6. 点击右上角 **打印（Print）**。
7. 等待转换与出纸：经 V2.4.12 双核与异步 USB 优化后，单页 A4 原生 1200 × 600 dpi 转换约 **3.7 秒** + USB 传输约 **0.5 秒**（多页自动并行重叠），随后 HP 1020 开始定影进纸，请耐心等待几秒不要重复点打印。

### 2. 如何验证 iPhone 确实跑在了 1200 × 600 dpi？

在电脑终端查询开发板 `/state`（替换访问码和板子地址）：

```bash
curl -s -X POST -H "X-Print-Key: 12345678" http://hp1020-hd.local/state
```

查看返回 JSON 中的 `lastJob` 字段：

```json
"lastJob": { "dpi": 1200, "outBpp": 2, "zjsBytes": 233059 }
```

只要 `"dpi": 1200` 且 `"outBpp": 2`，即确认 iPhone 已走原生 1200 × 600 dpi 无损路径。

### 3. 备选：iPhone 浏览器网页打印

如果某个 App 不支持系统打印菜单，也可以直接在 Safari 打开 `http://hp1020-hd.local/`（或 `http://板子IP/`），输入访问码登录，在「**网页打印**」区选择 PDF（支持填写页码范围如 `1-3,5`）或多张图片批量打印。

> 网页打印由浏览器 Canvas 按 600 dpi 栅格化生成，日常打印 PDF 仍建议优先使用 **iPhone 系统 AirPrint**，画质更细腻。

---

## 八、Windows 7 / 10 / 11 添加打印机（TCP 9100 与 IPP）

### Windows 7（通过 TCP `9100` 端口 + HP 1020 官方驱动，V2.4.16+）

Windows 7 未内置 Microsoft IPP Class Driver，请使用固件提供的 **`9100` Raw 透传端口**配合 HP LaserJet 1020 官方 Windows 驱动：

1. 在 Windows 7 打开 **设备和打印机 → 添加打印机 → 添加本地打印机**；
2. 端口选择 **创建新端口 → `Standard TCP/IP Port`** → 下一步；
3. 主机名或 IP 地址填开发板局域网 IP（例如 `192.168.1.80`），**取消勾选**「查询打印机并自动选择要使用的驱动程序」→ 下一步；
4. 若弹出「需要额外端口信息」，选 **自定义（Custom）→ 设置（Settings）**：
   - 协议选 **`Raw`**，端口号确认 **`9100`**；
   - **取消勾选「已启用 SNMP 状态」** → 确定 → 下一步；
5. 驱动列表选择已安装的 **HP LaserJet 1020** 官方 Windows 驱动完成添加；
6. 添加完成后右键该打印机 → **打印机属性 → 端口** → **取消勾选「启用双向支持」** → 确定，即可正常 `Ctrl + P` 打印。

### Windows 10（1809+） / Windows 11

- 可直接使用系统自带无驱 IPP：设置 → 蓝牙和其他设备 → 打印机和扫描仪 → 添加设备 → 手动添加 → 按名称选择共享打印机，填 `http://板子IP:631/ipp/hd`（驱动选 `Microsoft IPP Class Driver`）；
- 或同样按上方 Windows 7 步骤通过 `9100` 端口 + HP 1020 驱动添加。

---

## 九、常见排坑速查

| 现象 | 排查要点 |
|---|---|
| **烧录连不上串口 / 报错** | 确认插的是开发板 `UART / COM` 口、线材支持数据传输、没有其他串口工具占用；尝试降速 `--baud 115200`，或按住 `BOOT` 短按 `RST` 手动进下载模式。 |
| **搜不到 `HP1020-Setup` 热点** | 确认开发板是 **ESP32-S3 N16R8**，先拔掉打印机只接 5 V 独立供电，短按 `RST` 等 10 秒再搜；仍无热点则用串口 115200 看启动日志。 |
| **`192.168.4.1` 打不开** | 手机/电脑连接热点时必须点「保持连接」、关闭代理/VPN、关闭移动数据自动切换，在地址栏手输完整 `http://192.168.4.1/`。 |
| **接上打印机后无反应 / 未见 `03F0:2B17`** | 检查是否误插到了 `UART` 口（必须插**原生 `USB / OTG` 口**）；检查 OTG 转接线是否支持主机模式、板载 VBUS 供电是否打开、打印机是否已通电开机。 |
| **网页提示「等待约 42 秒」后失败** | 检查 ESP32 供电是否足够（避免电脑弱供电 USB 口导致欠压复位），断电重启打印机与 ESP32 后重试。 |
| **macOS / iPhone 搜不到 `HP LaserJet 1020 Plus HD`** | ① 先看网页是否已「就绪」（未就绪不广播）；② 确认设备与板子同网段、路由器未开 AP/访客隔离、未禁 mDNS；③ 在 iPhone 开关一次 Wi-Fi 刷新列表；④ macOS 可改用「方法 2」按 IP 手动添加 `/ipp/hd`。 |
| **点击打印无反应或报错** | 确认打印选项为 **A4、单面、1 份**；确认没有另一台设备正在打印；如打印机刚重新开机，需等约 42 秒加载启动固件就绪后再打。 |
| **iPhone 打出来依然发糊** | 核对是否误选了旧版缓存条目（必须选带 `HD` 的 `HP LaserJet 1020 Plus HD`）；查 `/state` 的 `lastJob` 确认 `dpi=1200, outBpp=2`。 |
| **路由器换了板子 IP** | 优先访问 `http://hp1020-hd.local/`，或在路由器后台查看设备列表并给 ESP32 绑定静态 DHCP IP；也可连 `HP1020-Setup` 访问 `http://192.168.4.1/` 查看当前局域网 IP。 |
