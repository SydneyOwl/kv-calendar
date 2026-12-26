# Kindle Voyage Calendar

**English** · [简体中文](README_CN.md)

Turn your Kindle Voyage into an E Ink desk calendar. Use the built-in calendar or display calendar images from your own HTTPS service.

Running `kv-app` on a Kindle requires a **jailbroken Kindle Voyage**. Keep a reliable SSH connection that gives you a root shell. [USB SSH (USBNetwork)](https://wiki.mobileread.com/wiki/USBNetwork) is recommended for installation and troubleshooting after boot setup.

The author's device is a **Kindle Voyage (7th generation)** running firmware **5.12.2**.

<p align="center">
  <a href="docs/images/kindle-calendar.jpg"><img src="docs/images/kindle-calendar.jpg" alt="Kindle Voyage showing the local calendar and weather" height="330"></a>
  <a href="docs/images/kindle-device.jpg"><img src="docs/images/kindle-device.jpg" alt="Kindle Voyage showing device information and power controls" height="330"></a>
  <a href="docs/images/kindle-tools.jpg"><img src="docs/images/kindle-tools.jpg" alt="Kindle Voyage showing the stopwatch, countdown, and other tools" height="330"></a>
</p>

> [!IMPORTANT]
> - This project is still in testing. Some features may be unstable or behave unexpectedly.
> - This is an independent third-party app for the Kindle Voyage. The software is provided as is. See the [MIT License](LICENSE) for warranty and liability terms.
> - Installing software on a jailbroken Kindle or modifying system jobs can disrupt normal operation, disable stock features such as automatic updates, or cause data loss. Back up the device and keep a way to recover it before modifying the system. Read the optional deployment scripts before running them as root.
> - Optional weather data is subject to the provider’s terms and pricing. [QWeather service terms](https://dev.qweather.com/en/docs/terms/) · [QWeather pricing](https://dev.qweather.com/en/docs/finance/pricing/)

## Calendar modes

Choose **Local** or **Remote** under **Settings → Calendar → Calendar source**. On first launch, the app selects Remote if `calendar.conf` contains a valid remote configuration. Otherwise, it selects Local. The app saves your selection. After editing the configuration, tap the selected mode again to reload it.

On the Local or Remote Calendar home screen, press PagePress five times in quick succession to lock or unlock the page. Either PagePress button counts, with less than 600 ms between presses. While the lock icon is visible beside **Calendar**, taps and ordinary page turns are ignored, and the calendar keeps updating. When unlocked, presses in a shorter sequence turn pages once the app has waited 600 ms for the next press. Restarting the app clears the lock.

![Calendar source settings showing the Local and Remote options](docs/images/local-remote.png)

### Local mode

The Kindle uses its system clock to draw the time, date, and monthly calendar on the device. For a calendar without weather, keep an empty, readable `calendar.conf` in the app directory. Set the time format, time zone, and first day of the week in **Settings → Calendar**.

**Weather is optional.** To display it, get an API key from [QWeather](https://dev.qweather.com/en/) and add these three entries to the same `calendar.conf` file.

```ini
api_host=weather.example.com
api_key=your_qweather_api_key
location=116.41,39.92
```

Use the API hostname and key from the QWeather console. Enter only the hostname in `api_host`. Set `location` to the longitude and latitude in decimal degrees, in that order. The app sends coordinates to two decimal places.

In Local mode, go to **Settings → Calendar → Enable weather** and select **On**. On the same page, choose a temperature unit and an update interval of 15, 30, 60, or 120 minutes. The default is 30 minutes.

Open **API usage this month** below the update interval to check this Kindle's request attempts and edit the monthly limit. The default is **10,000** attempts. **Unlimited** keeps counting without a cap. Each endpoint attempt counts, including connection failures and timeouts. At the limit, the calendar keeps its last weather data and resumes updates when the device enters a new month or the limit is raised above the current count.

With weather enabled, the app requests these QWeather endpoints according to the age of its cache.

| Endpoint | Purpose | When requested |
| --- | --- | --- |
| `/weather/v1/current` | Current temperature, feels-like temperature, humidity, and wind | Every weather update |
| `/weather/v1/hourly` | Hourly forecast used to calculate the chance of rain over the next 12 hours | When the cache reaches one hour or is empty |
| `/weather/v1/daily` | Today’s high and low temperatures, sunrise, and sunset | When the cache reaches six hours or is missing today’s forecast |
| `/airquality/v1/current` | Current air quality index (AQI) | When the cache reaches one hour or is empty |

The calendar's `Updated` time tracks the current conditions. It changes to `Outdated` when that observation is older than the selected update interval. Rain, AQI and daily forecasts age independently as shown above. The calendar keeps usable older values and marks their labels with `*`, explained by `* Stale` in the footer. Yesterday's high, low, sunrise and sunset disappear when the forecast day ends.

Run `tail -n 20 /tmp/kindle-weather.log` in **Tools → Local Terminal** to see recent requests. Each entry shows device time, endpoint, elapsed milliseconds, HTTP status and error. These sample entries show a successful observation and an AQI timeout.

```text
2026-12-25T15:59:53+0800 endpoint=weather/v1/current elapsed_ms=2850 http=200 error=-
2026-12-25T16:00:20+0800 endpoint=airquality/v1/current elapsed_ms=24120 http=- error=WorkerTimeout
```

`http=-` means no HTTP status was available. `error=-` means the request and parsing succeeded. All requests in a refresh share a 30-second deadline. If the worker times out, `WorkerTimeout` identifies the active endpoint and how long that request ran. Logs omit API keys, coordinates and response bodies. At 64 KiB the log rotates to `/tmp/kindle-weather.log.1`, keeping one previous file. A reboot may clear both files.

All four endpoints share the **50,000 free requests per calendar month** under QWeather’s Weather and Basic Services. A Kindle running around the clock with the default 30-minute interval and a working cache uses about **100 requests per day**, or **3,000 per 30 days**. With weather off, the local calendar makes no weather requests. [QWeather pricing](https://dev.qweather.com/en/docs/finance/pricing/) · [Console usage statistics](https://console.qweather.com/statistic) · [API key usage limits](https://dev.qweather.com/en/docs/configuration/authentication/)

### Remote mode

Use Remote mode to design your own calendar screen. Your server generates the image however you like. The Kindle downloads it periodically and shows it on the **Calendar** page. The photo below shows how a server-provided image appears on the device.

<p align="center">
  <a href="docs/images/kindle-remote.jpg"><img src="docs/images/kindle-remote.jpg" alt="Kindle Voyage in Remote mode displaying a photo returned by the server" height="370"></a>
</p>

The [self-hosted remote calendar guide](docs/remote-calendar-en.md) shows how to serve a static PNG and documents the HTTPS endpoint, optional authentication, and optional tappable sensor charts.

## Run on Kindle

> [!IMPORTANT]
> - These steps require a jailbroken Kindle Voyage with root shell access over SSH.
> - Before installation, connect once to confirm that you can reach the root shell. Keep USB SSH available so you can reconnect even if the Kindle loses Wi-Fi.
> - **Local Terminal opens without a password by default.** If you start the app as root using the steps below, anyone using the terminal can run commands as root. Before sharing the Kindle, set an app password under **Settings → Security**.

### Try it manually

1. Download and extract `kindle-voyage-calendar-<version>.zip` from GitHub Releases, or use the `dist/arm/bin/kv-app` you [built from source](#build-from-source). Copy `kv-app` and [calendar.conf.example](calendar.conf.example) to `/mnt/us/kindle-calendar/` on the Kindle.
2. Copy `calendar.conf.example` to `calendar.conf`. For offline use, an empty, readable file is enough. Enter any configuration values directly after `=` without quotes, and keep the completed file on the device.

   - See [Calendar modes](#calendar-modes) for weather and self-hosted image configuration.
   - To upgrade, stop the calendar, replace `kv-app` with the copy from the new release, and start the calendar again.

3. Pause any other scheduled screen refreshes, then run the following commands from the Kindle’s SSH shell.

   ```sh
   cd /mnt/us/kindle-calendar
   chmod +x kv-app
   ./kv-app /mnt/us/kindle-calendar
   ```

Press `Ctrl+C` to exit a manual run. If Upstart is already running the calendar, stop that instance first.

The Kindle app enables its watchdog by default. After a crash or unexpected exit, the watchdog restarts the app after five seconds. Repeated failures double the delay up to five minutes. Ten minutes of stable operation reset it to five seconds. A normal exit (`Ctrl+C` or `SIGTERM`) or an already running instance prevents a restart. Pass `--no-watchdog` to disable it.

If a single `eips` call takes longer than 10 seconds, the app sends a kill signal to the display process group and treats the refresh as failed. A failed partial refresh triggers a full-page redraw. The app waits five seconds between failed full-page attempts and exits after ten consecutive failures so the watchdog can restart it when enabled.

## Deploy on a jailbroken Kindle

[Try the app manually](#try-it-manually) and confirm that the calendar displays correctly, then exit with `Ctrl+C`. Use USB SSH for boot setup and troubleshooting.

### Start the dedicated calendar at boot

At boot the preparation job waits up to 60 seconds for the script, executable and configuration. It checks for `eips` and runs `kv-app --help` before disabling the screensaver, stopping the stock interface and some background services including automatic updates, and enabling PagePress. On startup failure, the job tries to display a small message near the top left using `eips`, asking you to check the files and reboot. It leaves stopped services off.

1. Copy the entire `deploy/` folder from the ZIP or the repository to the Kindle so its contents are under `/mnt/us/kindle-calendar/deploy/`.
2. Run the following commands in the Kindle’s root shell. These install the script that keeps the calendar screen active and both required Upstart jobs, then mount the system partition read-only again.

   ```sh
   cp /mnt/us/kindle-calendar/deploy/scripts/disable-kindle-services.sh /mnt/us/disable-kindle-services.sh
   chmod +x /mnt/us/disable-kindle-services.sh
   mntroot rw && cp /mnt/us/kindle-calendar/deploy/disable-kindle-services.conf \
       /mnt/us/kindle-calendar/deploy/kindle-calendar.conf /etc/upstart/
   mntroot ro
   ```

3. Reboot the Kindle and wait for the calendar to appear. To update the boot setup, follow the same three steps to replace the script and both job files together.

If the calendar does not appear, check `/tmp/kindle-calendar.log` and `/tmp/disable-kindle-services.log` over SSH. To stop the calendar temporarily, run `stop kindle-calendar`.

To restore the stock reading interface, run `mntroot rw`, move `disable-kindle-services.conf` and `kindle-calendar.conf` out of `/etc/upstart/`, run `mntroot ro`, and reboot the Kindle.

### Scheduled Wi-Fi reconnect (optional)

On the author’s Kindle, Wi-Fi drops after about 5 to 12 days of uptime and fails to reconnect on its own. If your device does the same, you can schedule a reconnect.

Copy [restart-wifi.sh](deploy/scripts/restart-wifi.sh) to `/mnt/us/restart-wifi.sh` and add the [example cron entry](deploy/crontab/restart-wifi.cron) to the Kindle’s root crontab. The example runs daily at 06:00 in the Kindle’s system time, provided the device is awake. Use USB SSH when testing the script manually because it briefly disconnects Wi-Fi.

```sh
cp /mnt/us/kindle-calendar/deploy/scripts/restart-wifi.sh /mnt/us/restart-wifi.sh
mntroot rw
```

Append the following line to the root crontab, usually at `/etc/crontab/root`.

```cron
0 6 * * * /bin/sh /mnt/us/restart-wifi.sh
```

After saving, run `mntroot ro` to mount the system partition read-only again.

## Settings

Use **Settings → Hardware** to adjust the front light, PagePress pressure, and E Ink refresh waveform. Changes apply immediately across the app.

- `GC16` is the default and works well for grayscale calendars and sensor charts.
- `GL16` works well for text on white backgrounds and may leave more ghosting.
- `DU` refreshes quickly in black and white and may lose grayscale detail in calendar images.

Partial refreshes and waveforms other than `GC16` can leave ghosting. Set the full refresh interval to **Off**, 10 minutes, 30 minutes, or 1, 2, 4, 12, or 24 hours. The default is one hour. When the interval ends, the app refreshes the entire current page with `GC16` if the display has updated during that interval. The screen flashes briefly.

The first calendar frame on Kindle uses a full-screen `GC16` refresh.

The **Device** page shows the Wi-Fi connection status. Kindle manages the connection. To shut down or restart the Kindle, tap **Power off** or **Reboot** on the **Device** page and confirm.

The app reads `calendar.conf` and stores the selected source, each mode’s preferences, and hardware settings in `prefs.dat`. It leaves the legacy `settings.conf` file untouched.

## Local tools

- **Stopwatch** and **Countdown** work offline. Tap **Start**, **Pause**, or **Reset**. The PagePress next-page button starts or pauses the timer, and the previous-page button resets it. The countdown defaults to five minutes. When paused, tap the time or **Set duration**, select hours, minutes, or seconds, enter a value on the on-screen keypad, and tap **Apply**. The desktop preview also supports number keys, `Tab` to switch fields, and `Enter` to confirm. Timers keep running across pages for the life of the app process. When the countdown finishes, the screen flashes black and white three times. Either PagePress button stops the flashes early. Tap **Timer done** in the bottom bar to reopen the countdown.
- **QR Cards** includes **Guest Wi-Fi** and **Add card**. Add up to six custom cards, each with a title, a URL or short text, and an optional note. Tap **Save card** to display the QR code with its title and note. To remove a custom card, open **Edit card**, tap **Delete card**, and confirm. The app returns to the card list. It saves custom cards in `qr-cards.conf` in the app directory and reloads them on restart.
- **Guest Wi-Fi** generates a QR code locally for WPA, WPA2, and open networks. Enter the network name and password on the on-screen keyboard, then tap **Save Wi-Fi card**. The card displays the SSID and full password for manual entry. The Kindle stores the information in plain text in `wifi-card.conf`. Both card editors support printable ASCII. Use **Caps** to switch case and **Symbols** to open the symbol keyboard.
- **Local Terminal** opens a separate `/bin/sh` session on the Kindle and works offline. It opens without a password by default and inherits the privileges of `kv-app`. Commands run as root when the app runs as root. On a shared device, set an app password under **Settings → Security**. Enter commands on the on-screen keyboard and press Enter to run them. **History − / +** recalls commands, **PgUp / PgDn** or PagePress scrolls the output, and **Ctrl+C** interrupts the foreground command. The terminal accepts line input and displays printable ASCII. It supports ordinary shell commands and has no full-screen editor support. Leaving the terminal or going two minutes without user input closes the session and clears its input, history, and output from the app. Continuous output has no effect on the idle timeout. Changes made by commands persist.
- **Clean** appears at the bottom of the **Tools** list. Tap it to alternate between black and white screens. Press either PagePress button to stop and return to **Tools**.

## App password

Enter the same password twice under **Settings → Security** to enable protection. You can still browse the settings, and the app asks for the password before the first change. Leaving **Settings** or going idle for two minutes locks it again. Changing or removing the password requires the current password. With a password set, each terminal session requires separate authentication.

Passwords accept 1 to 64 printable ASCII characters. The app stores an Argon2id verifier with a random salt in `auth.dat`. To reset a forgotten password or recover from a damaged file, delete `auth.dat` from the app directory over USB and restart the app. Your preferences in `prefs.dat` are preserved. Anyone with USB write access can use this reset to open the terminal. QR cards remain unencrypted.

## On-device checklist

- Once the Remote calendar is loaded, use PagePress to turn pages in both directions on **Calendar**. Tap the bottom tabs to open **Device** and **Settings**, and confirm the buttons leave the selected tab unchanged.
- Disconnect from the network in Remote mode and tap a former sensor target. Confirm that the old chart stays closed. Reconnect and tap **Retry**. The calendar should reappear even if the server image is unchanged. On temporary images, only the bottom tabs should respond to touch.
- In Local mode, check the clock and date offline, across midnight, and after waking the Kindle. Check that the last row of a six-row month clears the navigation bar. Toggle weather and time formats to check for ghosting after partial refreshes.
- Stop **Clean** with each PagePress button and confirm that you return to **Tools**. Check that both timers still respond to PagePress.
- Run `id`, `pwd`, and `tty` in the terminal to check privileges, the working directory, and the separate terminal. Interrupt `sleep 30` with **Ctrl+C**. Check that the session closes when you leave, reach the idle timeout, or run `exit`. With a password set, confirm that canceling or entering an incorrect password leaves the shell closed.
- Check battery temperature in degrees Celsius and 1-, 5-, and 15-minute load averages on **Device**. Unavailable readings show **Unknown**.
- Adjust the front light with **−** and **+** in **Settings**. Level `0` is the Voyage’s lowest factory setting. **Light / Medium / Firm** map to pressure levels `0 / 1 / 2`. The app saves settings it can read back and restores them on startup.
- Change the sync interval in **Settings** and check that it applies to the next automatic image fetch.
- Switch the waveform in **Settings** and check that the selection updates immediately. Inspect **Calendar**, **Device**, and **Settings**, then confirm that the setting persists after a restart.
- If touch coordinates are offset, add `--trace-touch` to the startup command and tap the top-left and bottom-right corners. Check the coordinates in the terminal and adjust them with `--touch-rotate 90`, `--touch-flip-x`, or `--touch-flip-y`. The app detects the buttons and touchscreen by device name. To specify the input nodes, use `--keys /dev/input/event2 --touch /dev/input/event1`.

## Build from source

Use Zig 0.15.2. From the repository root, run `make arm` or `zig build --prefix dist/arm` to produce `dist/arm/bin/kv-app`. The static ARM binary targets the Voyage’s Cortex-A9 and Linux 3.0.35. The app uses Kindle’s `lipc-*` utilities to read and set device properties and `eips` to refresh the display. A background process runs the same executable for calendar sync.

The app uses DejaVu Sans glyphs. The glyphs and their license ship in `latin.bin`, so regular builds need no installed fonts or Python. To regenerate the glyphs, see [make-font.py](tools/make-font.py).

Weather icons come from [QWeather Icons v1.8.0](https://github.com/qwd/Icons/releases/tag/v1.8.0) ([MIT License](licenses/LICENSE.QWeather-Icons)). Sunrise, sunset, and location icons come from [Bootstrap Icons v1.13.1](https://github.com/twbs/icons/releases/tag/v1.13.1) ([MIT License](licenses/LICENSE.Bootstrap-Icons)). The app embeds the icons and licenses from `weather-icons.bin`, so they are available during builds and at runtime. To regenerate the icon atlas, follow [make-weather-icons.cjs](tools/make-weather-icons.cjs) to set up Node.js, Sharp, and the two source icon collections.

### Offline tests

Run `zig build test` with Zig 0.15.2 on Linux. The tests use temporary directories and a simulated display, with no Kindle, desktop session or online service required. The timeout test takes about ten seconds. On other systems, use `zig build test-bins` and run `unit`, `app-state`, `calendar-render` and `eips-timeout` from `zig-out/bin/` on Linux, plus `sh tests/boot.sh` from the repository root.

### Linux desktop preview

Use an X11 or XWayland session with the X11 and libpng development libraries available through `pkg-config`. From the repository root, run the following command.

```sh
make run
```

`make` or `make desktop` builds `dist/desktop/bin/kv-app-desktop`. `make run` uses `~/kv-app-preview` by default. To use a different data directory, run `make run DATA_DIR=/path/to/kv-data`. Set `ZIG=/path/to/zig` to choose a Zig executable or `ZIGFLAGS` to pass extra build flags.

Leave an empty `calendar.conf` in a new preview directory to try Local mode. Add a remote service configuration to use Remote mode. The app caches images by service and fetches them again if `calendar.source` is missing or does not match. The desktop terminal executes commands on the Linux host running the preview.

Resize the window as needed. Use a left mouse click or a single-finger tap mapped to the primary button. Turn pages with the Left and Right arrow keys or Page Up and Page Down. Press Esc to exit. The desktop preview shows the same calendar, charts, and bottom bar. Front light and PagePress pressure controls require a Kindle.

## License

The project code uses the [MIT License](LICENSE). DejaVu Sans glyphs and the two third-party icon collections retain their own licenses. See [Build from source](#build-from-source) for details.

The Kindle binary statically links musl and includes Zig compiler runtime code. The release ZIP includes their license notices. [musl copyright and licenses](licenses/LICENSE.musl) · [Zig license](licenses/LICENSE.Zig)
