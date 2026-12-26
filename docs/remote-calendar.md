# 自建远程日历服务

远程模式用 HTTPS 拉取服务端生成的 PNG。您可以用固定图片先跑通连接，再换成定期生成的日历、天气看板或传感器图表。

| 功能 | 是否必需 | 服务端要提供什么 |
| --- | --- | --- |
| 显示首页 | 必需 | HTTPS GET 接口，返回 `200 OK` 和一张 1072 × 1448 像素的 PNG |
| Bearer 鉴权 | 可选 | 校验 `Authorization` 请求头。开放访问时，设备端可留空 `client_key` |
| 侧键翻页 | 可选 | 在 `X-Display-Views` 响应头列出页面顺序，并为对应的 `view` 返回图片 |
| 点击图片跳转 | 可选 | 在首页 PNG 中写入 `kvHT` 点击区域，并为对应的 `view` 返回图片 |
| 临时插播图片 | 可选 | 返回临时图片，并在响应头提供到期时间 |

## 先用一张静态图片跑通

1. 准备一张 **1072 × 1448 像素**的竖版 PNG，保存为 `/srv/kv-calendar/calendar.png`。Kindle 会在底部 56 像素绘制导航栏，请把重要内容放在 `y < 1392` 的区域。
2. 将图片放在 HTTPS 路径 `/api/display/v1/calendar`。下面是 Caddy 的匿名访问示例。把 `calendar.example.com` 换成指向服务器的域名，并让 Caddy 提供 Kindle 可验证的 HTTPS 证书。[Caddy HTTPS 快速入门](https://caddyserver.com/docs/quick-starts/https)

   ```caddyfile
   calendar.example.com {
       handle /api/display/v1/calendar {
           root * /srv/kv-calendar
           rewrite * /calendar.png
           file_server
       }

       handle {
           respond 404
       }
   }
   ```

3. 启动服务后，先确认接口直接返回 `200 OK` 和 PNG。

   ```sh
   curl --fail --show-error --silent --dump-header - --output preview.png \
     'https://calendar.example.com/api/display/v1/calendar?sensor_links=1&batt=100&charge=Discharging'
   ```

4. 在 Kindle 的 `calendar.conf` 中写入基地址，然后在 **Settings → Calendar → Calendar source** 选择 **Remote**。

   ```ini
   url=https://calendar.example.com
   client_key=
   ```

## 请求与响应协议

客户端在 `url` 后拼接 `/api/display/v1/calendar`。例如 `url=https://calendar.example.com/desk` 对应的接口路径是 `/desk/api/display/v1/calendar`。`url` 支持 HTTPS 主机、可选端口和路径前缀。查询参数由客户端生成。

| 请求 | 查询参数 | 响应 |
| --- | --- | --- |
| 首页 `GET` | `sensor_links=1`、`batt`、`charge` | 首页 PNG，可附带视图列表和点击区域 |
| 传感器页 `GET` | `view=sensor-AABBCCDDEEFF`、`batt`、`charge` | 该 ID 对应的图表 PNG |

`batt` 是电量百分比，`charge` 是充电状态，例如 `Charging` 或 `Discharging`。设备读不到时会发送空值。服务端可以忽略这些字段。单图服务也可以忽略 `sensor_links`，直接返回普通首页 PNG。

成功响应使用 `200 OK`，建议设置 `Content-Type: image/png`。解压后的响应体最大为 8 MiB，Kindle 的单次同步限时为 30 秒。接口应通过 HTTPS 直接返回目标图片。传感器页返回 `404` 或 `405` 时，客户端会重新请求首页。

### 可选鉴权

服务端可为设备签发一个匹配 `[A-Za-z0-9_-]{43}` 的令牌。把令牌原文填到 `calendar.conf` 的 `client_key`，客户端会发出 `Authorization: Bearer <client_key>`。服务端校验失败时返回 `401` 或 `403`。`client_key` 留空或省略时，客户端会发出匿名请求。

使用自己的 CA 时，可以把可信 PEM 证书放在 Kindle 的应用目录，再设置 `ca_file=ca.pem`。该配置会让远程连接使用指定的 CA 文件。

## 页面列表和侧键翻页

在图片响应头中加入 `X-Display-Views`，用逗号分隔页面 ID。`calendar` 必须排在首位，后面可列最多 63 个互不重复的 `sensor-` ID，每个后缀为 12 位十六进制字符。

```http
X-Display-Views: calendar,sensor-AABBCCDDEEFF,sensor-001122334455
```

Kindle 会保存这个列表，按此顺序用 PagePress 侧键循环翻页。服务端收到相应的 `view` 时返回对应 PNG。省略响应头会保留上一次的列表。要把列表恢复为只有首页，明确返回 `X-Display-Views: calendar`。

传感器图表缓存上限为 64 MiB，首页和临时插播图单独保存。列表更新后，客户端会清理已移除的图表。超过上限时优先清理修改时间最早的图表，保留本次请求的图表。再次打开没有缓存的图表时需要联网。

## `sensor_links=1` 和点击区域

`sensor_links=1` 表示客户端请求的是**可携带点击区域的首页**。例如，服务端可以在首页画一行「客厅温度」，把那一行的矩形区域标记为 `sensor-AABBCCDDEEFF`。用户点这一行后，Kindle 向同一个接口发送 `view=sensor-AABBCCDDEEFF`，服务器返回客厅的图表 PNG。

点击区域来自首页 PNG 的 `kvHT` 数据块。点击时直接使用这个块里的 ID。复用同一份 ID 同时下发 `X-Display-Views`，就能同时支持触屏跳转和侧键翻页。

### `kvHT` 数据块格式

将 `kvHT` 放在 `IHDR` 之后，作为第二个 PNG 数据块，从文件偏移 33 字节处开始。数据块沿用 PNG 的长度、类型、数据和 CRC32 布局。CRC32 覆盖 4 字节类型 `kvHT` 和数据。

| 数据字段 | 编码 |
| --- | --- |
| 版本 | 1 字节，固定为 `0x01` |
| 每条点击记录 | 27 字节，连续排列 1 到 63 条 |
| 记录的前 8 字节 | 4 个大端无符号 16 位整数，依次为 `left`、`top`、`right`、`bottom` |
| 记录的后 19 字节 | ASCII 页面 ID，`sensor-` 加 12 位大写十六进制字符 |

坐标以 PNG 左上角为原点，右边界和下边界不计入点击区域。每条记录须满足 `0 ≤ left < right ≤ 1072`、`0 ≤ top < bottom ≤ 1392`。

下面的 Python 示例将客厅温度一行的点击区域写入首页。把示例坐标换成您绘制该行时使用的坐标。

```python
from pathlib import Path
import struct
import zlib

png = Path("calendar.png").read_bytes()
sensor_id = b"sensor-AABBCCDDEEFF"
record = struct.pack(">HHHH19s", 80, 700, 990, 795, sensor_id)
data = b"\x01" + record
chunk = b"kvHT" + data
kvht = struct.pack(">I", len(data)) + chunk + struct.pack(">I", zlib.crc32(chunk))
Path("calendar-linked.png").write_bytes(png[:33] + kvht + png[33:])
```

服务端处理页面时，可以按下面的规则路由。

- 首页请求带 `sensor_links=1` 时，返回上一步生成的 `calendar-linked.png`。
- `view=sensor-AABBCCDDEEFF` 时，返回您生成的客厅图表 `living-room.png`。
- 需要侧键翻页时，在响应头里附上同一份 `X-Display-Views` 列表。点击底部 **Calendar** 可返回首页。

## 可选临时图片

要临时插播一张照片或通知，返回普通 PNG，并加上 `X-Display-Source: queue` 和 `X-Display-Expires-Unix`，后者为到期时刻的 Unix 秒数。图片会暂时覆盖当前页面，到期后恢复原来的视图。临时图片仅用于展示，回到首页时可再次使用点击区域。

客户端会拒绝缺少到期时间、时间格式无效或已经过期的插播图。插播期间普通侧键翻页无效。
