#!/bin/sh

sleep 15
# Disable screensaver
lipc-set-prop com.lab126.powerd preventScreenSaver 1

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

lipc-set-prop com.lab126.deviced fsrkeypadEnable 1
lipc-set-prop com.lab126.deviced fsrkeypadPressure 2

if [ -f /mnt/us/booting.png ]; then
    eips -g /mnt/us/booting.png
fi
