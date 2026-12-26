# Kindle Voyage Calendar

[English](README.md) · **简体中文**

本项目旨在将您闲置的 Kindle Voyage 变作一台电子墨水桌面日历！您可以使用我们内置的日历模板，或从自己的 HTTPS 服务拉取日历图片!

在 Kindle 上运行 `kv-app` 需要**已越狱的 Kindle Voyage**。请保留可以进入 root shell 的稳定 SSH 连接，推荐使用 [USB SSH（USBNetwork）](https://wiki.mobileread.com/wiki/USBNetwork)，方便安装和开机部署后的排查。

笔者所用设备为 **Kindle Voyage（第 7 代）**，固件版本 **5.12.2**。

<p align="center">
  <a href="docs/images/kindle-calendar.jpg"><img src="docs/images/kindle-calendar.jpg" alt="Kindle Voyage 的本地日历和天气实拍" height="330"></a>
  <a href="docs/images/kindle-device.jpg"><img src="docs/images/kindle-device.jpg" alt="Kindle Voyage 的设备信息和电源按钮实拍" height="330"></a>
  <a href="docs/images/kindle-tools.jpg"><img src="docs/images/kindle-tools.jpg" alt="Kindle Voyage 的秒表、倒计时和其他工具实拍" height="330"></a>
</p>

> [!IMPORTANT]
> + 项目仍处在测试阶段，部分功能可能不稳定或错误。
> + 本项目是面向 Kindle Voyage 的独立第三方应用。软件按现状提供，保证和责任限制见 [MIT 许可](LICENSE)。
> + 在已越狱的 Kindle 上安装软件或修改系统任务，可能导致设备运行异常、原厂功能（包括自动更新）停用或数据丢失。修改系统前请先备份设备数据，并保留可用的恢复途径。以 root 权限运行可选部署脚本前，请先阅读脚本内容。
> + 可选天气数据适用服务提供方的条款和计费规则。[和风天气服务条款](https://dev.qweather.com/docs/terms/) · [和风天气定价](https://dev.qweather.com/docs/finance/pricing/)

## 日历模式

您可以在 **Settings → Calendar → Calendar source** 选择 **Local** 或 **Remote**。
首次启动时，如果 `calendar.conf` 里的远程配置格式有效，应用默认选 Remote，其余情况默认选 Local。
手动选定的模式会保存。编辑配置后，可以再点一次当前模式来重新读取配置。

在本地或远程日历的首页，快速连按 PagePress 侧键 5 次可锁定或解锁。任一侧键都计数，相邻两次间隔须小于 600 毫秒。锁定时，底部 **Calendar** 标签旁会显示小锁，触摸和普通翻页无效，日历照常更新。解锁时，未满 5 次的按键会在等待下一次按压 600 毫秒后执行普通翻页。重启应用后会自动解锁。

![Settings 中切换本地和远程日历的界面](docs/images/local-remote.png)

### 本地模式（Local）

此模式下Kindle根据系统时间在设备上绘制时钟、日期和月历。只看日历时，在应用目录保留一个可读的空 `calendar.conf` 即可。时间格式、时区和一周起始日可在 **Settings → Calendar** 调整。

**天气是可选项。** 要显示和风天气，请前往[和风天气](https://dev.qweather.com)申请apikey,并在同一个 `calendar.conf` 里填写以下三项。

```ini
api_host=weather.example.com
api_key=your_qweather_api_key
location=116.41,39.92
```

将 `api_host` 和 `api_key` 换成和风天气控制台提供的主机名和 API Key。
`api_host` 只填主机名，`location` 使用十进制度，按经度、纬度排序。客户端请求时将坐标保留两位小数。
配置后，在 Local 模式的 **Settings → Calendar → Enable weather** 选择 **On**。

点刷新间隔下方的 **API usage this month**，可查看这台 Kindle 本月的请求尝试次数并修改上限。默认每月 **10,000 次**，也可选择 **Unlimited**。每个接口的请求尝试单独计数，连接失败和超时也计入。达到上限后保留最后一次成功获取的天气，设备进入下个月或上限调高到已用次数以上时会恢复刷新。
同页可以选择温标，更新间隔可设为 15、30、60 或 120 分钟，默认为 30 分钟。

启用天气后，应用会按缓存状态请求以下和风天气接口。

| 接口 | 用途 | 请求时机 |
| --- | --- | --- |
| `/weather/v1/current` | 实时温度、体感、湿度和风况 | 每轮天气更新 |
| `/weather/v1/hourly` | 逐小时预报，用于计算未来 12 小时的降雨概率 | 缓存满 1 小时或暂无缓存 |
| `/weather/v1/daily` | 当天最高和最低温、日出及日落 | 缓存满 6 小时，或缺少当天的预报 |
| `/airquality/v1/current` | 实时空气质量指数 AQI | 缓存满 1 小时或暂无缓存 |

日历底部的 `Updated` 时间只对应实时天气。实时天气超过所设的更新间隔时会显示 `Outdated`。降雨概率、AQI 和每日预报各自按上表判断是否过期。仍可用的旧值会保留，项目名旁的 `*` 和底部的 `* Stale` 提醒你这些值已过期。跨日后不会沿用前一天的最高温、最低温或日出日落时间。

在 Kindle 的 **Tools → Local Terminal** 中运行 `tail -n 20 /tmp/kindle-weather.log` 可查看最近的天气请求。每条记录包含设备时间、接口、耗时（毫秒）、HTTP 状态码和错误原因。下面的示例中，实时天气请求成功，AQI 请求超时。

```text
2026-12-25T15:59:53+0800 endpoint=weather/v1/current elapsed_ms=2850 http=200 error=-
2026-12-25T16:00:20+0800 endpoint=airquality/v1/current elapsed_ms=24120 http=- error=WorkerTimeout
```

`http=-` 表示未取得 HTTP 状态码，`error=-` 表示请求和数据解析成功。整轮刷新共用 30 秒。达到时限时，`WorkerTimeout` 会标明当时正在请求的接口和该接口已用的时间。日志不包含密钥、坐标或响应正文。日志达到 64 KiB 后轮换，保留上一份 `/tmp/kindle-weather.log.1`。重启可能清空这些临时文件。

四个接口都属于和风天气的「天气和基础服务」，合计计入每个自然月前 **50,000 次**的免费额度。单台 Kindle 全天运行、按默认 30 分钟更新且缓存正常时，预计约 **100 次／天、3,000 次／30 天**。关闭天气后，本地日历的天气请求量为 0。[和风天气定价](https://dev.qweather.com/docs/finance/pricing/#天气和基础服务) · [控制台数据统计](https://console.qweather.com/statistic) · [API Key 用量限制](https://dev.qweather.com/docs/configuration/authentication/)

### 远程模式（Remote）

此模式针对希望自己定制日历页面的用户。

此模式下，您自己的服务器负责生成图片，Kindle 定期下载并在 Calendar 页显示。
您可以自己实现服务，用任何方式生成画面。下图示范服务器返回一张照片时的显示效果。

<p align="center">
  <a href="docs/images/kindle-remote.jpg"><img src="docs/images/kindle-remote.jpg" alt="Kindle Voyage 在远程模式下显示服务器返回的照片" height="370"></a>
</p>

从一张静态 PNG 开始部署，或为首页加上可点击的传感器图表入口，参见[自建远程日历服务](docs/remote-calendar.md)。

## 在 Kindle 上运行

> [!IMPORTANT]
> + 以下步骤仅适用于已越狱、可以通过 SSH 进入 root shell 的 Kindle Voyage。
> + 安装前先实际连接一次，确认能进入 root shell，并保留稳定的 SSH 入口。推荐用 USB SSH，这样即使 Kindle 的 Wi-Fi 中断，也可以通过 USB 重新连接设备。
> + **本机终端（Local Terminal）默认免密。** 按下文以 root 权限启动日历后，使用本机终端的人可以执行 root 命令。与他人共用设备前，请先在 **Settings → Security** 设置应用密码。

### 试跑一下！

1. 从 GitHub Releases 下载并解压 `kindle-voyage-calendar-<版本>.zip`，或使用自己编译的 `dist/arm/bin/kv-app`。将 `kv-app` 和 [calendar.conf.example](calendar.conf.example) 放到 Kindle 的 `/mnt/us/kindle-calendar/`。
2. 将样例 `calendar.conf.example` 复制为 `calendar.conf`。纯离线可用可读的空文件。按需要填写以下配置，等号后直接写值，不加引号。已填写的文件只保留在设备上。

   - 天气和自建图片服务的配置示例见[日历模式](#日历模式)。
   - 升级时先退出日历，用新版安装包中的 `kv-app` 替换旧文件，再启动日历。

3. 如果设备有其他定时刷屏任务请先暂停。

   ```sh
   cd /mnt/us/kindle-calendar
   chmod +x kv-app
   ./kv-app /mnt/us/kindle-calendar
   ```

手动试跑时按 `Ctrl+C` 退出。若 Upstart 已在运行日历，先停止该实例再手动启动。

Kindle 版默认带守护进程。应用崩溃或异常退出后，等 5 秒自动重启，连续失败时间隔逐次翻倍，最长 5 分钟，稳定运行 10 分钟后恢复为 5 秒。正常退出（`Ctrl+C`、`SIGTERM`）或已有实例在运行时不重启。加 `--no-watchdog` 可关闭守护。

单次 `eips` 刷屏超过 10 秒时，应用会向刷屏进程组发送终止信号，并将本次刷屏记为失败。局刷失败后会尝试重绘整个页面。整页重绘失败后等待 5 秒再试，连续失败 10 次后应用退出，由已启用的守护进程重启。

## 已越狱 Kindle 的开机部署

先[手动试跑](#试跑一下)，确认日历能正常显示，再按 `Ctrl+C` 退出。开机部署和排查时建议通过 USB SSH 连接 Kindle。

### 开机启动专用日历屏

开机时最多等待 60 秒让脚本、程序和配置文件就绪。准备任务会检查 `eips` 并试运行 `kv-app --help`。检查通过后才会关闭屏保，停止原厂界面和部分后台服务（包括系统自动更新），启用 PagePress，再启动日历。启动失败时会尝试用 `eips` 在屏幕左上方显示英文小字，提示检查文件并重启，不会自动重启原厂服务。

1. 把安装包或仓库里的 `deploy/` 文件夹原样复制到 Kindle 的 `/mnt/us/kindle-calendar/`，使里面的文件位于 `/mnt/us/kindle-calendar/deploy/`。
2. 在 Kindle 的 root shell 执行下面整段命令。它会安装保持日历常亮的脚本和两个开机任务，完成后把系统分区恢复为只读。

   ```sh
   cp /mnt/us/kindle-calendar/deploy/scripts/disable-kindle-services.sh /mnt/us/disable-kindle-services.sh
   chmod +x /mnt/us/disable-kindle-services.sh
   mntroot rw && cp /mnt/us/kindle-calendar/deploy/disable-kindle-services.conf \
       /mnt/us/kindle-calendar/deploy/kindle-calendar.conf /etc/upstart/
   mntroot ro
   ```

3. 重启 Kindle，等日历自动显示。更新开机部署时，也按这三步一起替换脚本和两个任务配置。

如果日历没出现，可用 SSH 查看 `/tmp/kindle-calendar.log` 和 `/tmp/disable-kindle-services.log`。要暂时退出日历，可运行 `stop kindle-calendar`。

要恢复原厂阅读界面，运行 `mntroot rw`，把 `disable-kindle-services.conf` 和 `kindle-calendar.conf` 移出 `/etc/upstart/`，再运行 `mntroot ro` 并重启 Kindle。

### 定时重连 Wi-Fi（可选）

笔者的 Kindle 在连续开机约 5 到 12 天后 Wi-Fi 会掉线且无法自动恢复。如果您的设备也有类似问题，可以用脚本定时重连。

把 [restart-wifi.sh](deploy/scripts/restart-wifi.sh) 放到 `/mnt/us/restart-wifi.sh`，再把[示例定时条目](deploy/crontab/restart-wifi.cron)加入 Kindle 的 root 定时任务。示例在每天 06:00（Kindle 系统时间）运行，设备当时需要处于唤醒状态。手动测试时请使用 USB SSH，因为脚本会短暂断开 Wi-Fi。

```sh
cp /mnt/us/kindle-calendar/deploy/scripts/restart-wifi.sh /mnt/us/restart-wifi.sh
mntroot rw
```

在 Kindle 的 root 定时表末尾添加下面这一行。定时表通常位于 `/etc/crontab/root`。

```cron
0 6 * * * /bin/sh /mnt/us/restart-wifi.sh
```

保存后运行 `mntroot ro`，把系统分区恢复为只读。

## 设置

在 **Settings → Hardware** 调整前灯、按压力度和电子墨水屏刷新波形。选中后立即应用到日历和应用界面。

- `GC16` 是默认模式，适合日历和传感器图的灰阶内容。
- `GL16` 适合白底文字，可能有更多残影。
- `DU` 是快速黑白模式，日历图片中的灰阶可能无法正确显示。

局部刷新和非 GC16 模式会积累残影。定时全刷可选 `Off`、10 分钟、30 分钟和 1、2、4、12、24 小时，默认 1 小时。到时间且期间有过刷新时，当前页面会以 `GC16` 完整刷新一次（屏幕会闪一下）。

Kindle 上的日历首帧会以 `GC16` 全屏刷新。

Device 显示 Wi-Fi 连接状态。Wi-Fi 由 Kindle 系统管理。

在 Kindle 的 **Device** 页点 **Power off** 或 **Reboot**，再确认关机或重启。

应用只读 `calendar.conf`。来源、两组偏好和硬件设置保存在 `prefs.dat`，旧的 `settings.conf` 不读取、不迁移、不删除。

## 本地工具

- **Stopwatch** 和 **Countdown** 可在断网时使用。点 `Start` / `Pause` 和 `Reset`，或用 PagePress 的下一页键开始或暂停、上一页键重置。倒计时默认 5 分钟。暂停时点时间或 `Set duration`，选中时、分或秒后用屏幕数字键输入，再点 `Apply`。桌面预览也可以用实体数字键输入、`Tab` 切换字段、`Enter` 确认。切到别的页面后计时仍继续，结束时屏幕黑白闪烁 3 次（按 PagePress 侧键可提前停止），底栏显示 `Timer done`，点它可打开倒计时。计时状态保存在本次 KV 进程中。
- **QR Cards** 里有默认的 **Guest Wi-Fi** 和 `Add card`。可添加最多六张卡片，填写标题、二维码内容（网址或短文字）和可选备注。点 `Save card` 打开二维码，标题和备注显示在卡片上。要删除自定义卡片，打开它的 `Edit card`，点 `Delete card` 并确认，删除后返回列表。自定义卡片保存在应用目录的 `qr-cards.conf`，重启后会读回。
- **Guest Wi-Fi** 用屏幕键盘输入网络名和密码，点 `Save Wi-Fi card` 本地生成二维码。卡片同时显示 SSID 和完整密码，访客也可以手动连接。支持 WPA / WPA2 和开放网络，资料明文保存在 Kindle 的 `wifi-card.conf`。两种卡片的键盘均支持可打印的 ASCII 字符，`Caps` 切换字母大小写，`Symbols` 打开符号键盘。
- **Local Terminal** 在本机打开独立的 `/bin/sh`，不需要网络或 SSH。终端默认免密，继承 `kv-app` 的运行权限。如果 `kv-app` 以 root 运行，终端中的命令也会以 root 执行。多人共用设备时，建议先在 **Settings → Security** 设置应用密码。 用屏幕键盘输入命令，按 Enter 执行。History − / + 调取历史，PgUp / PgDn 或侧键翻看输出，Ctrl+C 中断前台命令。终端按行输入，显示可打印 ASCII 字符，适合运行普通 Shell 命令，不支持全屏编辑器。离开终端或连续两分钟没有用户操作，会关闭会话并清除应用内的输入、历史和回显。持续输出不会延长会话。命令对设备所做的修改仍会保留。
- **Clean** 在 Tools 列表最下方。点按后屏幕黑白交替，按任一 PagePress 侧键停止并返回 Tools。

## 应用密码

在 **Settings → Security** 输入两次相同的密码以启用保护。设密后仍可浏览设置，首次更改前需要验证。离开 Settings 或闲置两分钟后重新上锁。修改和移除密码需验证原密码。设置密码后，每次进入终端都要单独验证。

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

## 从源码构建

使用 Zig 0.15.2。在此目录运行 `make arm` 或 `zig build --prefix dist/arm`，生成 `dist/arm/bin/kv-app`。静态 ARM 二进制面向 Voyage 的 Cortex‑A9 和 Linux 3.0.35。设备属性通过 Kindle 的 `lipc-*` 读取和设置，刷屏通过 `eips` 完成。日历同步由同一个可执行文件的后台进程处理。

英文字形使用 DejaVu Sans。字形数据和许可随 `latin.bin` 内置，日常构建无需安装字体或 Python。需要重新生成字形时参见 [make-font.py](tools/make-font.py)。

天气图标取自 [QWeather Icons v1.8.0](https://github.com/qwd/Icons/releases/tag/v1.8.0)（[MIT 许可](licenses/LICENSE.QWeather-Icons)）。日出、日落和定位图标取自 [Bootstrap Icons v1.13.1](https://github.com/twbs/icons/releases/tag/v1.13.1)（[MIT 许可](licenses/LICENSE.Bootstrap-Icons)）。图标和许可随 `weather-icons.bin` 编入程序，构建和显示时都无需下载图标。只有重新生成图集时才需要按 [make-weather-icons.cjs](tools/make-weather-icons.cjs) 的说明准备 Node.js、Sharp 和两套图标的源文件。

### 离线测试

在 Linux 上用 Zig 0.15.2 运行 `zig build test`。测试使用临时目录和模拟刷屏程序，不需要连接 Kindle、图形界面或在线服务。超时测试会等待约 10 秒。其他系统可运行 `zig build test-bins`，在 Linux 上执行 `zig-out/bin/` 中的 `unit`、`app-state`、`calendar-render`、`eips-timeout` 和仓库中的 `sh tests/boot.sh`。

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

Kindle 版静态链接 musl，并包含 Zig 编译器运行时代码。发行 ZIP 随附两者的许可声明。[musl 版权及许可](licenses/LICENSE.musl) · [Zig 许可](licenses/LICENSE.Zig)
