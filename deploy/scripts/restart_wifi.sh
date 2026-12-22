#!/bin/sh

# ===== Restart Kindle WiFi =====

# Disable WiFi
lipc-set-prop com.lab126.wifid enable 0 >/dev/null 2>&1

# Give wifid a moment to shut down
sleep 2

# Enable WiFi
lipc-set-prop com.lab126.wifid enable 1 >/dev/null 2>&1

# Wait for connection
i=0
while [ $i -lt 30 ]; do
    state=$(lipc-get-prop com.lab126.wifid cmState 2>/dev/null)

    if [ "$state" = "CONNECTED" ]; then
        exit 0
    fi

    sleep 1
    i=$((i + 1))
done

exit 1
