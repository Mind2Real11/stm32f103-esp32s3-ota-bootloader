# STM32F103 + ESP32-S3 OTA Bootloader

用 ESP32-S3 给 STM32F103C8T6 更新固件。用户可以在 ESP32 网页上传 STM32 App 的 `.bin`，也可以让 ESP32 从 HTTPS 固件源下载。ESP32 负责接收、校验和缓存固件，STM32 Bootloader 通过 UART 分包读取并写入 App 区。

STM32 使用单 App 分区。ESP32 Flash 上的两个缓存槽用于保留可恢复镜像和暂存新镜像，刷写中断后，Bootloader 可以重新请求同一份固件。

## 项目架构

```mermaid
flowchart LR
    Browser["手机或电脑浏览器"] -->|"连接 ESP32 热点并上传 .bin"| Web["ESP32-S3 · 本地管理网页"]
    Server["HTTPS 固件源"] -->|"manifest.json 和 .bin"| Download["ESP32-S3 · 下载任务"]
    Web --> Cache["ESP32 Flash · 双槽缓存"]
    Download --> Cache
    Web -->|"开始升级"| Transfer["ESP32 UART · 升级调度"]
    Cache --> Transfer
    Transfer <-->|"UART · 115200 8N1"| STM["STM32F103 · Bootloader / App"]
    STM --> Flash["STM32 Flash · App 区和 OTA Info"]
```

| 端 | 技术栈 | 职责 |
| --- | --- | --- |
| STM32F103C8T6 | C、STM32Cube HAL、CMSIS、CubeMX、Keil MDK / Arm Compiler 6 | 启动判定、UART 收发、Flash 擦写、App 跳转 |
| ESP32-S3 | C++、PlatformIO、Arduino-ESP32、FreeRTOS | SoftAP、HTTPS 下载、Flash 双槽缓存、Preferences/NVS 持久化 |
| 管理网页 | HTML、CSS、原生 JavaScript、Arduino WebServer | 选文件、上传、显示升级状态和进度、配置固件源 |
| 构建与校验 | Python 3 标准库、Intel HEX、CRC-32/ISO-HDLC | 从 App HEX 导出 OTA BIN，生成带 `APP_VALID` 的首烧 HEX |

## 硬件接线

- STM32 端使用 **STM32F103C8T6**，按 **64 KiB Flash、20 KiB SRAM** 规划。
- ESP32 端当前使用 **ESP32-S3、16 MiB Flash**，PlatformIO 板卡配置为 `4d_systems_esp32s3_gen4_r8n16`。
- 下表是两块板之间的升级线。首次烧录 STM32 时，另外将 DAP-Link 的 SWDIO、SWCLK、GND 分别接到 STM32 的 `PA13`、`PA14`、`GND`。

| ESP32-S3 | STM32F103C8T6 | 信号方向 |
| --- | --- | --- |
| `IO17`（UART1 TX） | `PA10`（USART1 RX） | ESP32 → STM32 |
| `IO18`（UART1 RX） | `PA9`（USART1 TX） | STM32 → ESP32 |
| `GND` | `GND` | 共地 |

两边使用 **3.3 V UART**。断电时接好三根线，再分别给两块板供电。串口参数为 `115200`、`8N1`、无流控。ESP32 的 USB 串口用于日志和指令，连接 STM32 的 UART1 用于 OTA。

## Flash 布局

| STM32 分区 | 起始地址 | 结束地址（含） | 大小 | 页号 |
| --- | --- | --- | --- | --- |
| Bootloader | `0x08000000` | `0x08003FFF` | 16 KiB | 0–15 |
| App | `0x08004000` | `0x0800FBFF` | 47 KiB | 16–62 |
| OTA Info | `0x0800FC00` | `0x0800FFFF` | 1 KiB | 63 |

App 的链接地址和中断向量表都指向 `0x08004000`。编译后可查看 `App.map` 的 `Load Region LR_IROM1`，应显示 `Base: 0x08004000`、`Max: 0x0000BC00`。

ESP32 的 [分区表](project-esp32/partitions.csv) 为 STM32 固件留出两个 64 KiB 槽。

| 分区名 | 偏移 | 大小 |
| --- | --- | --- |
| `stm32_fw_alt` | `0xBF0000` | 64 KiB |
| `stm32_fw` | `0xC00000` | 64 KiB |

当前可恢复镜像所在的槽会保留。新固件写入另一个槽，通过长度、向量表和回读 CRC32 校验后，才显示为「待升级固件」。STM32 确认 `APP_VALID` 后，ESP32 才把本次镜像设为可恢复镜像。

## 从源码编译并首次烧录

### 1. 在 Keil 编译两个 STM32 目标

打开 [project.uvprojx](project/MDK-ARM/project.uvprojx)，安装 STM32F1 Device Family Pack，在目标下拉框依次选 **Bootloader** 和 **App** 并编译。可用的构建组合为 Arm Compiler 6.7 和 Keil STM32F1xx DFP 2.4.1。

编译后得到：

- `project/MDK-ARM/project/project.hex` 用于烧录 Bootloader。
- `project/MDK-ARM/App/App.hex` 用于导出 App 的 BIN 和首次烧录用的 HEX。

### 2. 导出 App BIN，并搭建 ESP32 工程

从仓库根目录执行转换脚本。脚本只依赖 Python 3 标准库。

```sh
python project-esp32/tools/prepare_stm32_app.py
```

| 生成文件 | 用途 |
| --- | --- |
| `project-esp32/stm32_app.bin` | **网页 OTA 上传**。作为原始 App 镜像，也会在 ESP32 编译时嵌入，用于没有有效缓存时初始化恢复镜像 |
| `project/MDK-ARM/App/App_with_ota_info.hex` | **通过 SWD 首次烧录 STM32**。包含 App 和匹配的 `APP_VALID` 记录 |

[PlatformIO 配置](project-esp32/platformio.ini) 当前写为 `platform = espressif32`。新环境若从默认注册表装到不同版本，可在该文件的对应环境下把这一行改成以下已验证的 pioarduino 平台版本。该版本使用 Arduino-ESP32 3.3.9。 [pioarduino 55.03.39](https://github.com/pioarduino/platform-espressif32/releases/tag/55.03.39)

```ini
platform = https://github.com/pioarduino/platform-espressif32/releases/download/55.03.39/platform-espressif32.zip
```

从仓库根目录编译 ESP32 工程。PlatformIO 的预构建脚本也会自动运行上面的 App 转换。 [PlatformIO 构建命令](https://docs.platformio.org/en/stable/core/userguide/cmd_run.html)

```sh
pio run -d project-esp32
```

### 3. 首次烧录 STM32

下面以 DAP-Link 和 pyOCD 为例。命令从仓库根目录运行。也可以使用支持 SWD 的烧录工具，按 HEX 文件内的地址写入。 [pyOCD 目标支持](https://pyocd.io/docs/target_support.html)

```sh
python -m pip install pyocd
pyocd pack install stm32f103c8
pyocd list
pyocd load -t stm32f103c8 -f 100000 --erase sector project/MDK-ARM/project/project.hex project/MDK-ARM/App/App_with_ota_info.hex
```

两个 HEX 写完后复位 STM32，确认 `BOOT0 = 0`。烧录过程会覆盖相应页中的原程序。如果使用已安装的 Keil Pack，也可在 pyOCD 命令中通过 `--pack` 指定展开后的 Pack 目录。 [pyOCD 烧录选项](https://pyocd.io/docs/options.html)

### 4. 烧录 ESP32

接上 ESP32 的 USB 串口，在设备列表里找到对应端口。下面的 `COM11` 是 Windows 示例，按实际端口替换。首次上传会写入 ESP32 固件和项目分区表。

```sh
pio device list
pio run -d project-esp32 -t upload --upload-port COM11
```

## 日常开发怎么得到新的 BIN

1. 修改 STM32 App 的代码并保存。
2. 在 Keil 切到 **App** 目标，执行 Build，检查构建结果。
3. 从仓库根目录运行 `python project-esp32/tools/prepare_stm32_app.py`，或执行 `pio run -d project-esp32`。
4. 把 `project-esp32/stm32_app.bin` 上传到 ESP32 的网页。

转换脚本会输出字节数和 CRC32。两次生成的固件内容相同时，脚本保留已有文件和修改时间。只更新 STM32 的业务代码时，可以在导出 BIN 后直接走网页 OTA。

## 网页使用

### 本地上传

1. 打开 ESP32 的 USB 串口监视器，波特率设为 **115200**。发送一个小写 `i`，或者复位 ESP32 查看启动日志。
2. 在 `OTA_AP SSID=... PASS=... URL=...` 中读取热点名称和密码。串口工具用文本发送。如果日志显示十六进制 `03`，说明点到了发送 Ctrl+C 的按钮。
3. 手机或电脑连接 `STM32-OTA-xxxxxx`，保持热点连接，用浏览器打开 **`http://192.168.4.1/`**。本地上传可以离线使用。
4. 点击 **选择文件**，选中 `stm32_app.bin`，再点击 **上传固件**。
5. 等待提示「上传和回读校验通过」，并确认「待升级固件」有大小和 CRC32，再点击 **开始升级**。
6. 等设备状态显示 **STM32 已确认 APP_VALID**，然后检查新 App 的实际行为。

![ESP32 OTA 网页：已校验的待升级固件、选择文件和上传按钮](docs/ota-web.png)

*界面示例。截图由工程内的网页源码生成，显示的是示例缓存状态。*

### HTTPS 下载

1. 打开「从 HTTPS 下载」下的「配置 Wi-Fi 和固件源」，填写 ESP32 可连接的 Wi-Fi 名称、密码、`manifest.json` 地址和服务器根 CA 证书（PEM）。
2. 在同一个 HTTPS 目录放置清单和 `stm32_app.bin`。清单中的 `size` 填写转换脚本输出的字节数，`crc32` 填写对应的 8 位十六进制校验值。
3. 保存配置，等网页显示 Wi-Fi 已连接，再点「检查并下载」。待固件校验成功后，点击「开始升级」。

下面是清单格式示例，发布时使用对应 BIN 的实际长度和校验值。

```json
{
  "version": "1.0.0",
  "size": 7616,
  "crc32": "9C233DB9",
  "file": "stm32_app.bin"
}
```

### 升级时的数据流

```mermaid
sequenceDiagram
    actor User as 浏览器
    participant ESP as ESP32-S3
    participant App as STM32 App
    participant Boot as STM32 Bootloader
    User->>ESP: 上传 BIN 或触发 HTTPS 下载
    ESP->>ESP: 写入备用槽并回读校验
    User->>ESP: 开始升级
    ESP->>ESP: 持久化本次升级镜像
    ESP->>App: 通知升级并发送镜像信息
    App->>App: 写入 NEED_UPDATE 并复位
    Boot->>ESP: 握手并请求镜像信息
    Boot->>ESP: 请求偏移 0 的数据块
    ESP-->>Boot: 返回首块
    Boot->>Boot: 校验向量表、记录 UPDATING、擦除 App 区并写入首块
    loop 请求后续数据块
        Boot->>ESP: 请求指定偏移
        ESP-->>Boot: 返回对应固件内容
        Boot->>Boot: 写入 App 区
    end
    Boot->>Boot: 校验完整 App 并提交 APP_VALID
    Boot-->>ESP: 确认升级完成
    Boot->>App: 复位后启动已校验的 App
```

刷写期间掉电时，STM32 重新上电会根据 `NEED_UPDATE` 或 `UPDATING` 留在 Bootloader，并从偏移 `0` 重新请求固件。ESP32 保留本次升级使用的缓存。完成应答丢失时，ESP32 可以向支持状态查询的 App 核对已生效镜像的长度和 CRC32。

## 在 App 中加入自己的逻辑

STM32 实际运行的入口在 [project/MDK-ARM/usr/main.c](project/MDK-ARM/usr/main.c)。这个文件由 **App 和 Bootloader 两个目标共用**，Bootloader 目标定义了 `BOOTLOADER_BUILD`。

以加 OLED 为例：

1. 把驱动写到 `oled.c` / `oled.h`，把显示内容和刷新周期放进业务模块，例如 `app_oled.c` / `app_oled.h`。将这些 `.c` 文件加入 Keil 的 **App** 目标，并为 App 设置所需的头文件路径和 OLED 外设。
2. 在共用 `main.c` 里，仅在 App 分支包含业务头文件。在 `MX_USART1_UART_Init()` 之后、`while (1)` 之前调用初始化。
3. 在 `while (1)` 中，紧接 `vOtaUpdatePoll()` 所在的代码块调用业务刷新。业务刷新可用 `HAL_GetTick()` 定时，主循环每轮都需要有机会接收升级通知。

下面只展示插入的代码，`vAppOledInit()` 和 `vAppOledPoll()` 由你的业务模块实现。

```c
/* 放在 main.c 的头文件区域。 */
#ifndef BOOTLOADER_BUILD
#include "app_oled.h"
#endif

/* 放在外设初始化之后、while (1) 之前。 */
#ifndef BOOTLOADER_BUILD
	vAppOledInit();
#endif

/* 放在 while (1) 内，OTA 轮询代码块之后。 */
#ifndef BOOTLOADER_BUILD
	vAppOledPoll();
#endif
```

只加入 App 目标的 `.c` 文件可以直接编写 App 业务。共用文件里访问 App 专用模块的包含语句和调用都放在 `#ifndef BOOTLOADER_BUILD` 内。现有的 PC13 LED 心跳由两个目标共用。

## 目录与共享代码

| 路径 | 内容 |
| --- | --- |
| [project/MDK-ARM/usr/main.c](project/MDK-ARM/usr/main.c) | STM32 App 和 Bootloader 的公共入口 |
| [project/MDK-ARM/usr/ota_update.c](project/MDK-ARM/usr/ota_update.c) | 同一文件内的两套 OTA 逻辑。App 处理升级通知并复位，Bootloader 拉取并写入固件 |
| [project/MDK-ARM/usr/ota_uart.c](project/MDK-ARM/usr/ota_uart.c)、[ota_info.c](project/MDK-ARM/usr/ota_info.c)、[ota_flash.c](project/MDK-ARM/usr/ota_flash.c) | STM32 两个目标共用的串口、OTA 状态日志和 Flash 操作 |
| [project/MDK-ARM/usr/boot_decision.c](project/MDK-ARM/usr/boot_decision.c)、[boot_jump.c](project/MDK-ARM/usr/boot_jump.c) | Bootloader 的启动判定、App 校验和跳转 |
| [project/Core](project/Core) | STM32 时钟、GPIO、USART、向量表设置等 CubeMX/HAL 工程代码 |
| [shared/ota_wire.h](shared/ota_wire.h) | STM32 和 ESP32 共用的 OTA 帧格式、CRC32、分包大小和 App 地址约束 |
| [project-esp32/src](project-esp32/src) | ESP32 串口升级调度、双槽缓存、HTTPS 下载和网页 |
| [project-esp32/tools/prepare_stm32_app.py](project-esp32/tools/prepare_stm32_app.py) | App HEX 转 BIN 和首次烧录 HEX 的生成脚本 |

## 移植到其他板卡

- **只换 ESP32-S3 开发板**。在 [platformio.ini](project-esp32/platformio.ini) 选择实际板卡，在 [ESP32 main.cpp](project-esp32/src/main.cpp) 调整 UART1 的 RX/TX。若 Flash 容量变化，重新规划 [partitions.csv](project-esp32/partitions.csv)，保留两个缓存分区标签，核对分区有足够空间且互不重叠。使用新分区表时一起重新烧录 ESP32 固件和分区表。
- **只换 STM32 的串口引脚**。在 [CubeMX 工程](project/project.ioc) 调整 STM32 端的串口外设、GPIO 和中断，核对 App 与 Bootloader 都初始化同一路串口。ESP32 和 STM32 的波特率遵循 [共享协议](shared/ota_wire.h)。
- **换 STM32 型号或 Flash 布局**。同步修改 Keil 两个目标的 ROM/RAM 范围、App 的向量表偏移、[Flash 擦写模块](project/MDK-ARM/usr/ota_flash.c)、[共享地址和校验范围](shared/ota_wire.h) 以及 [BIN 导出脚本](project-esp32/tools/prepare_stm32_app.py)。检查 Flash 擦除页、编程粒度和 SRAM 范围。若改变 App 容量，也要同步网页文件大小校验和 ESP32 缓存容量。
- **移到现有 App 工程**。保留 App 的向量表和链接偏移，接入 OTA 模块、USART 初始化和主循环中的 `vOtaUpdatePoll()`。先验证 SWD 首烧后能从 Bootloader 跳到 App，再验证 OTA。

## 常见问题

| 现象 | 检查项 |
| --- | --- |
| 「开始升级」是灰色 | 选择文件后还要点「上传固件」，等「待升级固件」显示大小和 CRC32 |
| 网页显示「Wi-Fi 未联网」 | 这个状态表示 ESP32 尚未连接外部 Wi-Fi。已连接 ESP32 热点时可以本地上传 |
| BIN 修改时间没变 | 检查 Keil 是否编译了 **App** 目标，并查看转换脚本输出的大小和 CRC32。固件内容相同会沿用原文件 |
| STM32 响应超时 | 检查 App 是否运行、OTA 轮询是否被长时间任务阻塞，以及 UART 的 TX/RX 交叉连接和 GND |
| 重新烧其他程序后网页升级失效 | 用 DAP-Link 恢复 `project.hex` 和 `App_with_ota_info.hex`，再走网页 OTA |

随仓库提供的第三方组件许可见 [STM32 HAL](project/Drivers/STM32F1xx_HAL_Driver/LICENSE.txt)、[CMSIS](project/Drivers/CMSIS/LICENSE.txt) 和 [STM32F1 CMSIS Device](project/Drivers/CMSIS/Device/ST/STM32F1xx/LICENSE.txt)。
