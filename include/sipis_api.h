/* Interface the kernel hands to ELF programs.
 * Programs run in ring 0 with no memory protection. */
#pragma once
#include <stdint.h>

#define SIPIS_API_VERSION 1

struct sipis_api {
    uint32_t version;
    void (*print)(const char *s);
    void (*print_dec)(uint32_t v);
};

typedef int (*sipis_entry_fn)(const struct sipis_api *api);
