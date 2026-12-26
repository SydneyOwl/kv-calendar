# Self-host a remote calendar

**English** · [简体中文](remote-calendar.md)

In Remote mode, the Kindle fetches a PNG from your server over HTTPS. Start with a static image to test the connection. Once it works, you can serve a calendar, weather dashboard, or sensor chart that your server regenerates periodically.

| Feature | Required? | What the server provides |
| --- | --- | --- |
| Home screen | Required | An HTTPS GET endpoint that returns `200 OK` and a 1072 × 1448 PNG |
| Bearer authentication | Optional | Validates the `Authorization` request header. For anonymous access, leave `client_key` blank on the Kindle |
| PagePress navigation | Optional | Lists pages in order in the `X-Display-Views` response header and serves an image for each `view` |
| Tappable regions | Optional | Embeds `kvHT` tap targets in the home PNG and serves an image for each target’s `view` |
| Temporary images | Optional | Returns a temporary PNG with an expiration time in the response headers |

## Start with a static image

1. Create a **1072 × 1448 pixel** portrait PNG and save it as `/srv/kv-calendar/calendar.png`. The Kindle draws its navigation bar over the bottom 56 pixels. Keep important content within `y < 1392`.
2. Serve the image at the HTTPS path `/api/display/v1/calendar`. This Caddy example allows anonymous access. Replace `calendar.example.com` with a domain that points to your server and configure Caddy to serve an HTTPS certificate the Kindle can verify. [Caddy HTTPS quick start](https://caddyserver.com/docs/quick-starts/https)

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

3. Start the server and verify that the endpoint returns `200 OK` and a PNG directly.

   ```sh
   curl --fail --show-error --silent --dump-header - --output preview.png \
     'https://calendar.example.com/api/display/v1/calendar?sensor_links=1&batt=100&charge=Discharging'
   ```

4. Add the base URL to `calendar.conf` on your Kindle, then select **Remote** in **Settings → Calendar → Calendar source**.

   ```ini
   url=https://calendar.example.com
   client_key=
   ```

## Request and response protocol

The client appends `/api/display/v1/calendar` to `url`. For example, `url=https://calendar.example.com/desk` produces the endpoint `https://calendar.example.com/desk/api/display/v1/calendar`. The base URL accepts an HTTPS host, an optional port, and an optional path prefix. The client generates the query parameters.

| Request | Query parameters | Response |
| --- | --- | --- |
| Home screen `GET` | `sensor_links=1`, `batt`, `charge` | Home PNG with an optional page list and tap targets |
| Sensor page `GET` | `view=sensor-AABBCCDDEEFF`, `batt`, `charge` | Chart PNG for the requested ID |

`batt` is the battery percentage. `charge` is the charging state, such as `Charging` or `Discharging`. The client sends an empty value when a reading is unavailable. The server can ignore both fields. A single-image server can also ignore `sensor_links` and return a regular home PNG.

Return `200 OK` for a successful request. Set `Content-Type: image/png` if possible. The response body after decompression is limited to 8 MiB, and each sync has a 30-second timeout. Serve the requested image directly over HTTPS. When a sensor page returns `404` or `405`, the client requests the home image again.

### Optional authentication

The server can issue a device token that matches `[A-Za-z0-9_-]{43}`. Put the raw token in the `client_key` field in `calendar.conf`. The client sends `Authorization: Bearer <client_key>`. Return `401` or `403` if the request fails authentication. Leaving `client_key` blank or omitting it allows the client to make anonymous requests.

If you use your own certificate authority, put the trusted PEM certificate in the Kindle app directory and set `ca_file=ca.pem`. The remote connection then uses that CA file.

## Page list and PagePress navigation

Add the `X-Display-Views` header to the image response with a comma-separated list of page IDs. Put `calendar` first, followed by up to 63 unique `sensor-` IDs. Each sensor ID ends in 12 hexadecimal characters.

```http
X-Display-Views: calendar,sensor-AABBCCDDEEFF,sensor-001122334455
```

The Kindle saves the list and cycles through the pages in that order when you press the PagePress buttons. Return the matching PNG when the server receives a `view` parameter. Omitting this response header keeps the previous list. To reset it to the home screen only, return `X-Display-Views: calendar`.

The sensor chart cache has a 64 MiB budget. Home and temporary images are stored separately. The client removes retired charts when the list changes and evicts the oldest modified charts first when over budget, preserving the requested chart. Opening an uncached chart requires a connection.

## `sensor_links=1` and tappable regions

`sensor_links=1` tells the server that the Kindle is requesting a **home image that can carry tap targets**. For example, you can draw a “Living room temperature” row on the home image and assign its rectangle the ID `sensor-AABBCCDDEEFF`. When the user taps that row, the Kindle requests the same endpoint with `view=sensor-AABBCCDDEEFF`, and the server returns the living room chart as a PNG.

The home PNG’s `kvHT` chunk stores the tap targets. The Kindle takes the page ID directly from that chunk when the user taps a target. List the same IDs in `X-Display-Views` to make those pages available through PagePress as well.

### `kvHT` chunk format

Insert `kvHT` immediately after `IHDR`, as the second PNG chunk starting at byte offset 33. Use the standard PNG layout of length, chunk type, data, and CRC32. Compute the CRC32 over the four-byte chunk type `kvHT` and the chunk data.

| Field | Encoding |
| --- | --- |
| Version | 1 byte, set to `0x01` |
| Tap records | 1 to 63 consecutive records, 27 bytes each |
| First 8 bytes of each record | Four unsigned big-endian 16-bit integers in the order `left`, `top`, `right`, `bottom` |
| Last 19 bytes of each record | An ASCII page ID consisting of `sensor-` followed by 12 uppercase hexadecimal characters |

Coordinates start at the top-left of the PNG. The right and bottom edges are excluded from the tap target. Each record must satisfy `0 ≤ left < right ≤ 1072` and `0 ≤ top < bottom ≤ 1392`.

This Python example adds one tap target for the living room temperature row. Replace the example coordinates with the rectangle you drew for that row.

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

Use the query parameters to choose which image to return.

- For a home request with `sensor_links=1`, return `calendar-linked.png`.
- For `view=sensor-AABBCCDDEEFF`, return the living room chart you generated, such as `living-room.png`.
- To support PagePress navigation, include the same `X-Display-Views` list in the response. Tap **Calendar** in the bottom bar to return to the home image.

## Optional temporary images

To display a photo or notice temporarily, return a regular PNG with `X-Display-Source: queue` and `X-Display-Expires-Unix`. Set the expiration to a Unix timestamp in seconds. The Kindle displays the temporary image over the current page and restores the previous view when it expires. Temporary images are display-only. Tap targets are available again when the home image returns.

The client rejects temporary images with missing, invalid or expired timestamps. Ordinary PagePress turns are ignored while a temporary image is displayed.
