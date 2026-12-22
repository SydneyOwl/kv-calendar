#ifndef KV_AUTH_H
#define KV_AUTH_H

#include "tools.h"

enum kv_prompt { KV_VERIFY, KV_SETUP };

struct kv_auth {
    enum kv_prompt prompt;
    const char *title;
    const char *error;
    char entry[2][65];
    int active;
    bool caps, symbols;
};

#endif
