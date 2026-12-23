# Kindle Voyage Calendar

**English** · [简体中文](README_CN.md)

Turn a Kindle Voyage into an E Ink desk calendar. The clock and monthly calendar work offline. Add a QWeather forecast or display calendar images from your own HTTPS service. The Kindle must be able to run native programs and give the app access to the touchscreen, PagePress buttons, and E Ink display.

[Run on Kindle](#run-on-kindle) · [Boot setup](#deploy-on-a-jailbroken-kindle) · [Sample configuration](calendar.conf.example) · [Build from source](#build-from-source) · [Release guide (Chinese)](docs/releases.md) · [Disclaimer](#disclaimer)

> **The local terminal opens without a password by default.** It inherits the app’s privileges. If `kv-app` runs as root, anyone holding the device can run commands as root. On a shared Kindle, set an app password under **Settings → Security** before handing it over.

## Disclaimer

This is an independent third-party project for the Kindle Voyage. The software is provided as is. See the [MIT License](LICENSE) for warranty and liability terms.

Installing software on a jailbroken Kindle or modifying system jobs can disrupt normal operation, disable stock functions such as automatic updates, or cause data loss. Back up your device and keep a way to recover it before making system changes. Review the optional deployment scripts before running them with root privileges.

Optional weather data is subject to the provider’s terms and pricing. [QWeather service terms](https://dev.qweather.com/en/docs/terms/) · [QWeather pricing](https://dev.qweather.com/en/docs/finance/pricing/)

## Run on Kindle

1. Download `kv-app` from GitHub Releases or [build it yourself](#build-from-source). Copy the executable and [calendar.conf.example](calendar.conf.example) to `/mnt/us/kindle-calendar/` on the Kindle.
2. Copy the example to `calendar.conf`. **For offline use, an empty, readable file is enough.** To enable online features, enter values directly after `=` without quotes. Keep the completed file on the device.
3. Pause any other scheduled screen refreshes and launch the app over SSH.

   ```sh
   cd /mnt/us/kindle-calendar
   chmod +x kv-app
   ./kv-app /mnt/us/kindle-calendar
   ```

Press `Ctrl+C` to exit the manual run. If Upstart already manages the app, stop that instance before launching it manually.

### Optional services

- **Local weather** — Enter your QWeather `api_host` (hostname only), `api_key`, and `location` (decimal longitude,latitude only, such as `location=116.41,39.92`). Requests use two decimal places. With weather disabled or configuration incomplete, the clock and calendar still work. Updates run every 30 minutes by default. Choose 15, 30, 60, or 120 minutes based on [QWeather pricing](https://dev.qweather.com/en/docs/finance/pricing/) and [API Key limits](https://dev.qweather.com/en/docs/configuration/authentication/). Each refresh calls several endpoints.
- **Remote calendar** — Set `url` to the HTTPS base URL of a [compatible server](#remote-sync) you provide. If the service requires authentication, enter the raw `client_key` without the `Bearer` prefix. For anonymous access, leave it blank or omit it. If the Kindle lacks the required root certificate, put a trusted PEM file in the app directory and set `ca_file=ca.pem`.
- **Updates** — Replace `kv-app` manually to upgrade. OTA updates are experimental and excluded from public builds. Setup instructions are not yet public.

### Automatic recovery

The Kindle watchdog restarts the app five seconds after a crash or unexpected exit. Repeated failures double the delay up to five minutes. Ten minutes of stable operation reset the delay. The watchdog respects normal exits (`Ctrl+C` or `SIGTERM`) and leaves an existing instance alone. Pass `--no-watchdog` to disable it. The app retries failed display refreshes every five seconds and exits after ten consecutive failures.

## Deploy on a jailbroken Kindle

Enable these options as needed on a jailbroken Kindle Voyage with root SSH access. Confirm the [manual run](#run-on-kindle) works, then stop it with `Ctrl+C`. Copy the repository's `deploy/` folder to `/mnt/us/kindle-calendar/deploy/`, keeping LF line endings. Run the commands below in the Kindle's root shell. [USBNetwork setup](https://wiki.mobileread.com/wiki/USBNetwork)

### Start the calendar at boot

[kindle-calendar.conf](deploy/kindle-calendar.conf) is the Upstart job. It waits up to 60 seconds for an executable `kv-app` and a readable `calendar.conf` under `/mnt/us/kindle-calendar/`. Kindle Voyage stores Upstart jobs under `/etc/upstart/`. [Voyage Upstart reference](https://www.mobileread.com/forums/showthread.php?t=359367)

```sh
mntroot rw && cp /mnt/us/kindle-calendar/deploy/kindle-calendar.conf /etc/upstart/kindle-calendar.conf
mntroot ro
start kindle-calendar
status kindle-calendar
```

If `start` reports an unknown job, run `initctl reload-configuration` if your firmware supports it, then try `start` again. A normal Kindle restart also loads the job. Check `/tmp/kindle-calendar.log` if startup times out. Use `stop kindle-calendar` to stop the current run. To disable startup, run `mntroot rw`, move `kindle-calendar.conf` out of `/etc/upstart/`, then run `mntroot ro`. [Upstart command reference](https://manpages.debian.org/wheezy/upstart/initctl.8.en.html)

### Keep the screen on for a dedicated calendar

Use this option after the calendar starts reliably and while you still have USB SSH access. [disable-kindle-services.sh](deploy/scripts/disable-kindle-services.sh) waits 15 seconds, prevents the screensaver, stops the stock interface and several system services including `otaupd`, and enables PagePress.

```sh
cp /mnt/us/kindle-calendar/deploy/scripts/disable-kindle-services.sh /mnt/us/disable-kindle-services.sh
chmod +x /mnt/us/disable-kindle-services.sh
```

For the current boot only, run `/bin/sh /mnt/us/disable-kindle-services.sh`. To run it at boot, install [disable-kindle-services.conf](deploy/disable-kindle-services.conf). It runs the executable script at `/mnt/us/disable-kindle-services.sh` once after the Kindle's `cmd` job starts. `stop/waiting` after it finishes is normal.

```sh
mntroot rw && cp /mnt/us/kindle-calendar/deploy/disable-kindle-services.conf /etc/upstart/disable-kindle-services.conf
mntroot ro
```

When updating an existing dedicated calendar setup, replace both Upstart job files and `/mnt/us/disable-kindle-services.sh` before rebooting.

To return to the stock reading interface, move `disable-kindle-services.conf` and, if installed, `kindle-calendar.conf` out of `/etc/upstart/` while the root filesystem is writable. Restore read-only mode and restart the Kindle to restore the system services.

### Reconnect Wi-Fi daily at 06:00

Copy [restart-wifi.sh](deploy/scripts/restart-wifi.sh) to the path specified in [restart-wifi.cron](deploy/crontab/restart-wifi.cron). The script briefly disconnects Wi-Fi and waits up to 30 seconds for it to reconnect. Use USB SSH if you run `/bin/sh /mnt/us/restart-wifi.sh` to try it immediately.

```sh
cp /mnt/us/kindle-calendar/deploy/scripts/restart-wifi.sh /mnt/us/restart-wifi.sh
ps | grep '[c]rond'
```

Check that `crond` is running and use the root crontab in its configured `-c` directory, commonly `/etc/crontab` on Kindle. If that is the directory in use, run `mntroot rw`, edit `/etc/crontab/root` (for example with `vi`), and add the following line once. Keep the other entries and run `mntroot ro` after saving. [BusyBox cron options](https://busybox.net/downloads/BusyBox.html#crond) · [Kindle crontab example](https://www.mobileread.com/forums/showthread.php?t=179201)

```cron
0 6 * * * /bin/sh /mnt/us/restart-wifi.sh
```

Cron uses the Kindle's system time and needs the Kindle to be awake at 06:00. If the daemon has yet to reload the edited crontab, it will read it on the next normal restart. To disable the schedule, remove just the line you added.

## Calendar modes

Choose a source under **Settings → Calendar**. On first launch the app selects Remote if its configuration is valid and Local otherwise. It remembers your selection through restarts and network outages.

- **Local** uses the system clock for the time, date, and monthly calendar. Choose a 12- or 24-hour clock, start the week on Monday or Sunday, and use the device time zone or a fixed UTC offset. The offset affects only the local calendar. The app leaves the system clock unchanged.
- **Remote** displays calendars, sensor charts, and temporary images from your server. Tap a sensor row marked `›` to see its chart. Tap **Calendar** in the bottom bar to return home. PagePress cycles through views in server order, even on images without touch targets.

Tap **QWeather** or the adjacent info icon at the bottom left of the weather panel to view data sources and notices. The app caches these with the weather for offline access. Tap **Close** or outside the dialog to dismiss it.

## Remote sync

The app sends a GET request to `/api/display/v1/calendar` under the configured base URL. The main view includes `sensor_links=1`, while sensor views specify `view`. Both include battery level (`batt`) and charging status (`charge`).

A configured key adds `Authorization: Bearer <client_key>`. Leaving the key empty or omitting it removes only that header. An invalid key or a rejected request never triggers an anonymous retry.

Remote sync runs every 60 seconds by default. Choose an interval from 15 seconds to 24 hours under **Settings → Calendar**, or tap **Sync now** in Settings or Device. The startup option `--interval SECONDS` applies until you save an interval.

Each sync has a 30-second timeout and an 8 MiB limit on the PNG after transfer decoding. On disconnection, the app hides the old image and its touch targets and shows **Network disconnected**. Other errors include **Server unavailable** and **Authentication failed**. Tap **Retry** to try immediately. Repeated failures double the retry interval up to the greater of 30 minutes and the selected interval. A successful sync restores the normal interval and display even if the image is unchanged.

The app stores the main image in `calendar.png`, sensor images in `calendar.sensor-*.png`, and view order in `calendar.views`. Temporary images use a separate cache. When they expire, the selected view returns. Every successful sync updates the Unix timestamp in `calendar.last-sync`. Device shows it to the second in the app process’s time zone.

## Hardware and preferences

**Settings → Hardware** applies front light, PagePress pressure, and waveform changes immediately across the app.

| Waveform | Use |
| --- | --- |
| `GC16` | Default grayscale mode for calendars and charts |
| `GL16` | Text on white backgrounds, with more potential for ghosting |
| `DU` | Fast black and white refreshes that can lose gray detail |

Partial refreshes and other waveforms can leave ghost images. Schedule a full refresh every 10 or 30 minutes or every 1, 2, 4, 12, or 24 hours. The default is one hour. Select **Off** to disable it. If the screen has refreshed during the interval, the app performs a full `GC16` refresh with a brief flash.

The Kindle app draws its first frame with a full `GC16` refresh.

Device shows Wi-Fi status. The Kindle manages connectivity.

On Kindle, choose **Power off** or **Reboot** on the **Device** page, then confirm the action. Both controls are disabled while the app checks for or installs an update.

The app reads `calendar.conf` without modifying it. It saves the source selection, preferences for each mode, and hardware settings in `prefs.dat`. It ignores the legacy `settings.conf` file and leaves it in place.

## Tools

### Stopwatch and countdown

Both work offline. Tap **Start**, **Pause**, or **Reset**. The next-page button starts or pauses the timer and the previous-page button resets it.

The countdown defaults to five minutes. While paused, tap the time or **Set duration**, select hours, minutes, or seconds, enter digits, and tap **Apply**. The desktop preview also accepts number keys, Tab to change fields, and Enter to confirm.

Timers keep running across pages until the app exits. When the countdown ends, the screen flashes three times. Either PagePress button stops the flashing. Tap **Timer done** in the bottom bar to reopen the countdown.

### QR cards

Open **QR Cards → Add card** to create up to six custom cards. Enter a title, a URL or short text, and an optional note. Tap **Save card** to display the code with its title and note. To remove a card, open **Edit card → Delete card** and confirm. Cards persist in `qr-cards.conf`.

**Guest Wi-Fi** generates a QR code locally for WPA, WPA2, or open networks. Enter the network name and password, then tap **Save Wi-Fi card**. The card displays the SSID and full password for manual entry. The Kindle stores them in plain text in `wifi-card.conf`. Both card editors support printable ASCII. Use **Caps** for case and **Symbols** for punctuation.

### Local terminal

Open a separate `/bin/sh` session on the device without a network connection or SSH. Type a command and press Enter. **History − / +** recalls commands, **PgUp / PgDn** or PagePress scrolls output, and **Ctrl+C** interrupts the foreground command.

The terminal accepts line input and displays printable ASCII. Full-screen editors are unsupported. Leaving the terminal or going two minutes without user input closes the session and clears the app’s input, history, and output. Continuous output does not extend the timeout. Changes made by commands persist.

### Clean

Tap **Clean** at the bottom of Tools to alternate black and white screens. Press either PagePress button to stop and return to Tools.

## App password

Enter the same password twice under **Settings → Security**. You can still browse settings freely. The first change requires authentication. Leaving Settings or staying idle for two minutes locks it again. Changing or removing a password requires the current password. Each terminal session requires separate authentication.

Passwords accept 1–64 printable ASCII characters. The app stores a salted Argon2id verifier in `auth.dat`. To reset a forgotten password or recover from a damaged file, delete `auth.dat` over USB and restart the app. Your preferences in `prefs.dat` remain intact. Anyone with USB write access can perform this reset. The password does not encrypt QR cards.

## Build from source

Use Zig 0.15.2. From the repository root, run `make arm` or the following command.

```sh
zig build --prefix dist/arm
```

The output at `dist/arm/bin/kv-app` is a static ARM executable for the Voyage’s Cortex-A9 and Linux 3.0.35. It uses Kindle’s `lipc-*` utilities for device properties and `eips` for display refreshes. A background process runs the same executable for calendar sync.

### Bundled assets

The DejaVu Sans glyphs and their license ship in `latin.bin`. Normal builds need neither Python nor installed fonts. See [make-font.py](tools/make-font.py) to regenerate the glyphs.

Weather icons come from [QWeather Icons v1.8.0](https://github.com/qwd/Icons/releases/tag/v1.8.0) ([MIT](licenses/LICENSE.QWeather-Icons)). Sunrise, sunset, and location icons come from [Bootstrap Icons v1.13.1](https://github.com/twbs/icons/releases/tag/v1.13.1) ([MIT](licenses/LICENSE.Bootstrap-Icons)). The app embeds the icons and licenses from `weather-icons.bin`. Only regeneration requires Node.js, Sharp, and both icon collections. See [make-weather-icons.cjs](tools/make-weather-icons.cjs).

### Linux desktop preview

Use an X11 or XWayland session with X11 and libpng development libraries discoverable through `pkg-config`. Run the following from the project root.

```sh
make run
```

- `make` or `make desktop` builds `dist/desktop/bin/kv-app-desktop` without starting it.
- `make run` uses `~/kv-app-preview` by default. Override it with `make run DATA_DIR=/path/to/kv-data`. Set `ZIG=/path/to/zig` to choose a compiler or `ZIGFLAGS` to pass additional options.
- Create an empty `calendar.conf` in the preview directory for Local. Configure a server for Remote. The cache is specific to each service. An image without a matching `calendar.source` triggers a fresh sync.

Resize the window as needed. Use a left click or a tap mapped to the primary mouse button. Turn pages with Left/Right or Page Up/Page Down. Press Esc to exit. The preview shows the same calendar, charts, and navigation. Front light and PagePress pressure controls require a Kindle. **Terminal commands run on the Linux host.**

## On-device checklist

- In Remote, use PagePress in both directions. On Device and Settings, verify that the buttons leave the selected tab unchanged.
- Disconnect Wi-Fi and tap a former sensor target. Confirm that the old chart stays closed. Reconnect and tap **Retry**. The calendar should return even if unchanged. Only the bottom tabs should respond on temporary images.
- In Local, check the clock and date offline, across midnight, and after wake. Check the last row of a six-week month against the navigation bar. Toggle weather and clock formats to check for ghosting.
- Stop **Clean** with each PagePress button. Verify both timers still respond to PagePress.
- Run `id`, `pwd`, and `tty` in the terminal to check privileges, working directory, and terminal allocation. Interrupt `sleep 30` with Ctrl+C. Verify session cleanup after leaving, timing out, or entering `exit`. With a password set, canceling or entering a wrong password should leave the shell closed.
- Check battery temperature in °C and 1-, 5-, and 15-minute load averages on Device. Unavailable readings show **Unknown**.
- Adjust the front light with **−** and **+**. Level 0 is the Voyage’s lowest factory setting. **Light / Medium / Firm** map to pressure levels 0 / 1 / 2. Confirm that settings read back successfully persist across restarts.
- Change the sync interval and check the next automatic fetch. Switch waveforms, inspect Calendar, Device, and Settings, and verify persistence after restarting.
- For misaligned touch input, start with `--trace-touch` and tap the upper-left and lower-right corners. Inspect the coordinates and adjust with `--touch-rotate 90`, `--touch-flip-x`, or `--touch-flip-y`. The app detects devices by name. Override the input nodes if needed with `--keys /dev/input/event2 --touch /dev/input/event1`.

## Repository layout

| Directory | Contents |
| --- | --- |
| [src/](src/) | C interface, device support, and tools, plus Zig networking, configuration, and storage |
| [assets/](assets/) | Embedded glyphs and icons |
| [tools/](tools/) | Font and icon generators |
| [deploy/](deploy/) | Optional Upstart jobs, cron entry, and device scripts |
| [licenses/](licenses/) | Third-party icon licenses |
| [.github/workflows/](.github/workflows/) | Firmware releases |

## License

The project code is available under the [MIT License](LICENSE). DejaVu Sans and the two third-party icon collections retain their [original licenses](#bundled-assets).
