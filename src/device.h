#ifndef KV_DEVICE_H
#define KV_DEVICE_H

#include "settings.h"

#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>

enum kv_setting {
    KV_SETTING_LIGHT,
    KV_SETTING_PRESSURE,
};

struct kv_device_info {
    char battery[32];
    char charging[32];
    char battery_temperature[24];
    char load_average[40];
    char wifi[40];
    char firmware[56];
    char storage[40];
};

int kv_battery_level(void);
const char *kv_charge_state(void);
void kv_read_device_info(struct kv_device_info *info);
int kv_read_device_level(enum kv_setting setting);
bool kv_enable_device(const struct kv_settings *settings);
bool kv_set_device_level(enum kv_setting setting, int value, struct kv_settings *settings,
                         int *current_level);
void kv_read_wifi(char *buffer, size_t size);
pid_t kv_start_power_command(bool reboot);
/* Kindle only. Returns 0 on success, -ETIMEDOUT on a stalled refresh, or -1. */
int kv_run_eips(char *const args[]);

#endif
