#ifndef KV_WEATHER_ICONS_H
#define KV_WEATHER_ICONS_H

#include "paint.h"

/* Reserved for the local view. Leave -1 available for missing weather. */
enum {
    WEATHER_SUNRISE = -2,
    WEATHER_SUNSET = -3,
    WEATHER_LOCATION = -4,
};

void weather_icon(struct surface *s, int code, struct rect bounds);

#endif
