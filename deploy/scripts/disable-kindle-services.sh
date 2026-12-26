#!/bin/sh

# Abort before stopping the stock UI if power management is unavailable.
lipc-set-prop com.lab126.powerd preventScreenSaver 1 || exit 1

# Stop system services on a dedicated calendar device
stop lab126_gui
stop x
# stop framework
stop otaupd
stop phd
stop tmd
stop todo
#stop mcsd
stop archive
stop dynconfig
stop dpmd
stop appmgrd
stop stackdumpd

stop iohwlogs
stop demd
stop perfd

# A touchscreen-only calendar is usable if PagePress cannot be enabled.
lipc-set-prop com.lab126.deviced fsrkeypadEnable 1 || echo "PagePress unavailable" >&2
