# Kindle Voyage Calendar

[English](README.md) · **简体中文**

把 Kindle Voyage 用作电子墨水桌面日历。离线可看时间和月历，也可以接入和风天气，或从自己的 HTTPS 服务拉取日历图片。需要能在设备上运行本机程序，并访问触屏、PagePress 和电子墨水屏。

[在 Kindle 上试跑](#在-kindle-上试跑) · [开机部署](#已越狱-kindle-的开机部署) · [配置样例](calendar.conf.example) · [从源码构建](#从源码构建) · [发布固件](docs/releases.md) · [免责声明](#免责声明)

## 日历模式

在 **Settings → Calendar** 切换日历来源。首次启动时，Remote 配置有效就选 Remote，否则选 Local。支持匿名访问的服务只需填写有效的 HTTPS 根地址。手动选择后会记住该来源，断网不会自动切换。

- **Local** 直接读系统时间，显示时钟、日期和月历。可选 12 或 24 小时制、周一或周日开头，以及设备时区或固定 UTC 偏移。偏移只影响本地日历。应用不校准系统时钟。
- **Remote** 显示兼容服务生成的日历、传感器图表和临时图片。点带 `›` 的传感器行查看曲线，点底部 Calendar 回首页。PagePress 侧键按服务器提供的页面顺序循环翻页，没有点击区域也可翻页。

Local 显示天气时，点天气区左下角的 **QWeather** 或旁边的信息图标，即可查看当前天气数据的来源和声明。来源随天气一起缓存，断网时也能查看。点 **Close** 或弹窗外的空白处即可收起。

**本机终端默认免密。** 如果设备由多人使用，建议先到 **Settings → Security** 设置应用密码。终端继承应用权限。若 `kv-app` 以 root 运行，持有设备的人就能以 root 身份执行命令。

## 免责声明

本项目是面向 Kindle Voyage 的独立第三方应用。软件按现状提供，保证和责任限制见 [MIT 许可](LICENSE)。

在已越狱的 Kindle 上安装软件或修改系统任务，可能导致设备运行异常、原厂功能（包括自动更新）停用或数据丢失。修改系统前请先备份设备数据，并保留可用的恢复途径。以 root 权限运行可选部署脚本前，请先阅读脚本内容。

可选天气数据适用服务提供方的条款和计费规则。[和风天气服务条款](https://dev.qweather.com/docs/terms/) · [和风天气定价](https://dev.qweather.com/docs/finance/pricing/)

## 在 Kindle 上试跑

1. 从 GitHub Releases 下载 `kv-app`，或使用自己编译的 `dist/arm/bin/kv-app`。将它和 [calendar.conf.example](calendar.conf.example) 放到 Kindle 的 `/mnt/us/kindle-calendar/`。
2. 将样例复制为 `calendar.conf`。纯离线可用可读的空文件。按需要填写以下配置，等号后直接写值，不加引号。已填写的文件只保留在设备上。

   - Remote 的 `url` 填写服务的 HTTPS 根地址。远程服务需自行提供，接口见[远程同步](#远程同步)。需要认证时填写服务端签发的 `client_key` 原文，不带 `Bearer`。如果兼容服务允许匿名访问，可将 `client_key` 留空或省略。若系统缺少根证书，可在应用目录放置可信 PEM 文件，并指定 `ca_file=ca.pem`。
   - Local 天气使用和风天气控制台的 `api_host`（只填主机名）、`api_key` 和 `location`（只接受十进制度坐标，顺序为经度,纬度，例如 `location=116.41,39.92`）。请求时坐标取两位小数。配置不全或关闭天气时只显示时钟和月历。天气间隔可选 15、30、60、120 分钟，默认 30 分钟。每轮会请求多个接口，选择间隔时请留意[和风天气定价](https://dev.qweather.com/docs/finance/pricing/)和 [API Key 用量限制](https://dev.qweather.com/docs/configuration/authentication/)。
   - 升级时手动替换 `kv-app` 即可。OTA 仍在测试中，公开版不编译此模块，暂不提供使用说明。

3. 如果设备有其他定时刷屏任务，先暂停它们，再通过 SSH 手动启动。

   ```sh
   cd /mnt/us/kindle-calendar
   chmod +x kv-app
   ./kv-app /mnt/us/kindle-calendar
   ```

手动试跑时按 `Ctrl+C` 退出。若 Upstart 已在运行日历，先停止该实例再手动启动。

Kindle 版默认带守护进程。应用崩溃或异常退出后，等 5 秒自动重启，连续失败时间隔逐次翻倍，最长 5 分钟，稳定运行 10 分钟后恢复为 5 秒。正常退出（`Ctrl+C`、`SIGTERM`）或已有实例在运行时不重启。加 `--no-watchdog` 可关闭守护。刷屏失败时每 5 秒重试，连续失败 10 次才退出。

## 已越狱 Kindle 的开机部署

以下选项可按需启用，适用于已越狱、可以通过 SSH 进入 root shell 的 Kindle Voyage。先按[手动试跑](#在-kindle-上试跑)确认日历正常，再按 `Ctrl+C` 退出。把仓库的 `deploy/` 文件夹复制到 `/mnt/us/kindle-calendar/deploy/`，保留 LF 换行。下面的命令都在 Kindle 的 root shell 中执行。[USBNetwork 安装说明](https://wiki.mobileread.com/wiki/USBNetwork)

### 让日历开机启动

[kindle-calendar.conf](deploy/kindle-calendar.conf) 是日历的 Upstart 任务。它最多等约 60 秒，直到 `/mnt/us/kindle-calendar/` 下的 `kv-app` 可执行、`calendar.conf` 可读。Voyage 的 Upstart 任务放在 `/etc/upstart/`。[Voyage 自启动参考](https://www.mobileread.com/forums/showthread.php?t=359367)

```sh
mntroot rw && cp /mnt/us/kindle-calendar/deploy/kindle-calendar.conf /etc/upstart/kindle-calendar.conf
mntroot ro
start kindle-calendar
status kindle-calendar
```

如果 `start` 报任务未知，固件支持时可执行 `initctl reload-configuration` 后再试，也可正常重启 Kindle 载入任务。启动超时可查看 `/tmp/kindle-calendar.log`。用 `stop kindle-calendar` 停止本次运行。要取消开机启动，执行 `mntroot rw`，把 `kindle-calendar.conf` 移出 `/etc/upstart/`，再执行 `mntroot ro`。[Upstart 命令参考](https://manpages.debian.org/wheezy/upstart/initctl.8.en.html)

### 让专用日历屏常亮

确认日历能稳定启动，并保留可用的 USB SSH，再启用此项。[disable-kindle-services.sh](deploy/scripts/disable-kindle-services.sh) 会等待 15 秒、阻止屏保、停止原厂界面和包括 `otaupd` 在内的部分后台服务，并启用 PagePress。

```sh
cp /mnt/us/kindle-calendar/deploy/scripts/disable-kindle-services.sh /mnt/us/disable-kindle-services.sh
chmod +x /mnt/us/disable-kindle-services.sh
```

只想在本次开机启用时，执行 `/bin/sh /mnt/us/disable-kindle-services.sh`。每次开机都要执行时，安装 [disable-kindle-services.conf](deploy/disable-kindle-services.conf)。该任务在 Kindle 的 `cmd` 服务启动后执行一次 `/mnt/us/disable-kindle-services.sh`，脚本执行完显示 `stop/waiting` 属正常。

```sh
mntroot rw && cp /mnt/us/kindle-calendar/deploy/disable-kindle-services.conf /etc/upstart/disable-kindle-services.conf
mntroot ro
```

更新已有的专用日历屏部署时，请在重启前一起替换两个 Upstart 配置和 `/mnt/us/disable-kindle-services.sh`。

要恢复原厂阅读界面，临时将系统分区挂载为可写，把 `disable-kindle-services.conf` 和已安装的 `kindle-calendar.conf` 移出 `/etc/upstart/`，恢复只读后重启 Kindle，让原厂服务随开机恢复。

### 每天 06:00 重连 Wi-Fi

把 [restart-wifi.sh](deploy/scripts/restart-wifi.sh) 复制到 [restart-wifi.cron](deploy/crontab/restart-wifi.cron) 中指定的路径。脚本会短暂断开 Wi-Fi，并等待最多 30 秒确认连回。如果要用 `/bin/sh /mnt/us/restart-wifi.sh` 立即试跑，请用 USB SSH，以免 Wi-Fi 断开时丢失会话。

```sh
cp /mnt/us/kindle-calendar/deploy/scripts/restart-wifi.sh /mnt/us/restart-wifi.sh
ps | grep '[c]rond'
```

确认 `crond` 在运行，并按进程的 `-c` 参数找到它使用的定时任务目录。Kindle 常见路径是 `/etc/crontab`。确认后执行 `mntroot rw`，用 `vi` 等编辑器打开 `/etc/crontab/root`，在文件末尾添加下面一行。保留原有条目，保存后执行 `mntroot ro`。[BusyBox cron 参数说明](https://busybox.net/downloads/BusyBox.html#crond) · [Kindle 定时任务示例](https://www.mobileread.com/forums/showthread.php?t=179201)

```cron
0 6 * * * /bin/sh /mnt/us/restart-wifi.sh
```

定时任务按 Kindle 系统时间执行，设备需要在 06:00 处于唤醒状态。如果 `crond` 尚未重读修改后的定时表，下次正常重启会载入。要取消定时重连，删掉刚添加的这一行。

## 远程同步

客户端在 `url` 后拼接 `/api/display/v1/calendar`，用 GET 拉取图片。首页带 `sensor_links=1`，传感器页带 `view`，两者都附带电量 `batt` 和充电状态 `charge`。填写 `client_key` 时发送 `Authorization: Bearer <client_key>`，留空或省略时只去掉该请求头。非空凭据格式错误或服务端拒绝认证时，客户端不会自动改用匿名请求。

Remote 默认每 60 秒后台同步。可在 **Settings → Calendar** 选择 15 秒到 24 小时的预设间隔，或在设置页和设备页点 `Sync now`。`--interval SECONDS` 可以指定尚未保存间隔时的启动默认值。

单次同步限时 30 秒，解压后的 PNG 上限为 8 MiB。确认断网时显示 `Network disconnected`，隐藏旧图和它的触控区。服务不可达时显示 `Server unavailable`，认证失败时显示 `Authentication failed`。点 `Retry` 可立即重试。连续失败时自动重试间隔逐次翻倍，上限取 30 分钟与所选间隔的较大值。成功后恢复原间隔，即使图片未变也会恢复显示。

`calendar.png` 和 `calendar.sensor-*.png` 分别保存首页和传感器页的图片，`calendar.views` 保存服务器提供的视图顺序。新版服务端的临时图片队列用独立缓存，图片到期后回到当前选中的页面。`calendar.last-sync` 每次同步成功时记录 Unix 时间戳，即使图片内容未变。设备页按 Kindle 上 KV 进程的时区显示该时间，精确到秒。

## 硬件与偏好

在 **Settings → Hardware** 调整前灯、按压力度和电子墨水屏刷新波形。选中后立即应用到日历和应用界面。

- `GC16` 是默认模式，适合日历和传感器图的灰阶内容。
- `GL16` 适合白底文字，可能有更多残影。
- `DU` 是快速黑白模式，日历图片中的灰阶可能无法正确显示。

局部刷新和非 GC16 模式会积累残影。定时全刷可选 `Off`、10 分钟、30 分钟和 1、2、4、12、24 小时，默认 1 小时。到时间且期间有过刷新时，当前页面会以 `GC16` 完整刷新一次（屏幕会闪一下）。

Kindle 上的日历首帧会以 `GC16` 全屏刷新。

Device 显示 Wi-Fi 连接状态。Wi-Fi 由 Kindle 系统管理。

在 Kindle 的 **Device** 页点 **Power off** 或 **Reboot**，再确认关机或重启。应用检查或安装更新时，这两个按钮会禁用。

应用只读 `calendar.conf`。来源、两组偏好和硬件设置保存在 `prefs.dat`，旧的 `settings.conf` 不读取、不迁移、不删除。

## 本地工具

- **Stopwatch** 和 **Countdown** 可在断网时使用。点 `Start` / `Pause` 和 `Reset`，或用 PagePress 的下一页键开始或暂停、上一页键重置。倒计时默认 5 分钟。暂停时点时间或 `Set duration`，选中时、分或秒后用屏幕数字键输入，再点 `Apply`。桌面预览也可以用实体数字键输入、`Tab` 切换字段、`Enter` 确认。切到别的页面后计时仍继续，结束时屏幕黑白闪烁 3 次（按 PagePress 侧键可提前停止），底栏显示 `Timer done`，点它可打开倒计时。计时状态保存在本次 KV 进程中。
- **QR Cards** 里有默认的 **Guest Wi-Fi** 和 `Add card`。可添加最多六张卡片，填写标题、二维码内容（网址或短文字）和可选备注。点 `Save card` 打开二维码，标题和备注显示在卡片上。要删除自定义卡片，打开它的 `Edit card`，点 `Delete card` 并确认，删除后返回列表。自定义卡片保存在应用目录的 `qr-cards.conf`，重启后会读回。
- **Guest Wi-Fi** 用屏幕键盘输入网络名和密码，点 `Save Wi-Fi card` 本地生成二维码。卡片同时显示 SSID 和完整密码，访客也可以手动连接。支持 WPA / WPA2 和开放网络，资料明文保存在 Kindle 的 `wifi-card.conf`。两种卡片的键盘均支持可打印的 ASCII 字符，`Caps` 切换字母大小写，`Symbols` 打开符号键盘。
- **Local Terminal** 在本机打开独立的 `/bin/sh`，不需要网络或 SSH。用屏幕键盘输入命令，按 Enter 执行。History − / + 调取历史，PgUp / PgDn 或侧键翻看输出，Ctrl+C 中断前台命令。终端按行输入，显示可打印 ASCII 字符，适合运行普通 Shell 命令，不支持全屏编辑器。离开终端或连续两分钟没有用户操作，会关闭会话并清除应用内的输入、历史和回显。持续输出不会延长会话。命令对设备所做的修改仍会保留。
- **Clean** 在 Tools 列表最下方。点按后屏幕黑白交替，按任一 PagePress 侧键停止并返回 Tools。

## 应用密码

在 **Settings → Security** 输入两次相同的密码以启用保护。设密后仍可浏览设置，首次更改前需要验证。离开 Settings 或闲置两分钟后重新上锁。修改和移除密码需验证原密码。每次进入终端都要单独验证。

密码支持 1 至 64 个可打印 ASCII 字符。应用用 Argon2id 和随机盐生成校验信息，单独保存在 `auth.dat`。如果忘记密码或文件损坏，通过 USB 删除应用目录内的 `auth.dat` 并重新启动应用即可恢复免密，`prefs.dat` 不受影响。因此应用密码无法防止可通过 USB 改动文件的人进入终端，也不会给二维码卡片加密。

## 实机检查

- Remote 日历加载后，检查 PagePress 是否能在 `Calendar` 中双向翻页。点击底部标签进入设备页和设置页，检查侧键不会切换标签。
- Remote 断网后点原传感器位置，确认不会打开旧曲线。恢复网络并点 Retry，确认即使服务器图片不变也能恢复日历。队列图片上只有底部标签可点。
- Local 在断网、跨日和唤醒后核对日期和时间。用六行月历检查末行不碰导航，切换天气和时制检查局刷残影。
- 在 Tools 点 Clean，分别用两个方向的侧键停止并确认回到 Tools。秒表和倒计时仍能用侧键控制。
- 在本机终端执行 `id`、`pwd` 和 `tty` 检查实际权限、目录和独立终端。用 `sleep 30` 测试 Ctrl+C。退出、闲置超时或执行 `exit` 后，确认会话已回收。设密后再验证取消、输错密码均不会启动 Shell。
- 设备页显示电池温度（摄氏度）和系统过去 1、5、15 分钟的平均负载。读数不可用时显示 `Unknown`。
- 设置页点 `−` 和 `+` 调整前灯。`0` 是 Voyage 原厂最低亮度档。按压力度 `Light / Medium / Firm` 对应 `0 / 1 / 2`。应用保存读回成功的设置，下次启动时恢复。
- 在设置页修改同步间隔，检查下一次自动拉图是否按新间隔执行。
- 在设置页切换刷新模式，确认选中项立即更新，查看日历、设备页和设置页的显示效果，并在重启后确认设置仍可读回。
- 如果触屏点位偏移，在启动命令中加 `--trace-touch`，依次点左上和右下，检查终端中的坐标。可以用 `--touch-rotate 90`、`--touch-flip-x` 或 `--touch-flip-y` 校正。应用按设备名找侧键和触摸屏，也支持 `--keys /dev/input/event2 --touch /dev/input/event1` 指定节点。

## 仓库结构

| 路径 | 内容 |
| --- | --- |
| [src/](src/) | C 界面、设备与工具，Zig 网络、配置与存储 |
| [assets/](assets/) | 直接编入程序的字形和图标 |
| [tools/](tools/) | 字形和天气图标生成器 |
| [deploy/](deploy/) | 可选的 Upstart、定时任务和设备脚本 |
| [licenses/](licenses/) | 第三方图标许可 |
| [.github/workflows/](.github/workflows/) | [发布固件](docs/releases.md) |

## 从源码构建

使用 Zig 0.15.2。在此目录运行 `make arm` 或 `zig build --prefix dist/arm`，生成 `dist/arm/bin/kv-app`。静态 ARM 二进制面向 Voyage 的 Cortex‑A9 和 Linux 3.0.35。设备属性通过 Kindle 的 `lipc-*` 读取和设置，刷屏通过 `eips` 完成。日历同步由同一个可执行文件的后台进程处理。

英文字形使用 DejaVu Sans。字形数据和许可随 `latin.bin` 内置，日常构建无需安装字体或 Python。需要重新生成字形时参见 [make-font.py](tools/make-font.py)。

天气图标取自 [QWeather Icons v1.8.0](https://github.com/qwd/Icons/releases/tag/v1.8.0)（[MIT 许可](licenses/LICENSE.QWeather-Icons)）。日出、日落和定位图标取自 [Bootstrap Icons v1.13.1](https://github.com/twbs/icons/releases/tag/v1.13.1)（[MIT 许可](licenses/LICENSE.Bootstrap-Icons)）。图标和许可随 `weather-icons.bin` 编入程序，构建和显示时都无需下载图标。只有重新生成图集时才需要按 [make-weather-icons.cjs](tools/make-weather-icons.cjs) 的说明准备 Node.js、Sharp 和两套图标的源文件。

### Linux 桌面预览

需要 X11 或 XWayland 会话，以及能通过 `pkg-config` 找到的 X11 和 libpng 开发库。在本目录执行以下命令。

```sh
make run
```

`make` 或 `make desktop` 只构建，生成 `dist/desktop/bin/kv-app-desktop`。`make run` 默认使用 `~/kv-app-preview`，也可用 `make run DATA_DIR=/path/to/kv-data` 指定数据目录。可通过 `ZIG=/path/to/zig` 选择 Zig，或通过 `ZIGFLAGS` 传递额外构建参数。

在新预览目录里留空 `calendar.conf` 即可体验 Local。填入远程服务配置后可选择 Remote。远程缓存按服务区分，只有图片而没有匹配的 `calendar.source` 时会重新同步。桌面版的本机终端在运行预览的 Linux 机器上执行命令。

窗口可缩放。用鼠标左键或系统映射为主键点击的单指触控操作，用方向键 ←／→ 或 Page Up／Page Down 翻页，按 Esc 退出。桌面版显示相同的日历、图表和底栏。前灯和 PagePress 压力设置只在 Kindle 上可用。

## 许可

项目代码使用 [MIT 许可](LICENSE)。DejaVu Sans 字形及两套第三方图标保留各自的许可，详见[资源说明](#从源码构建)。
