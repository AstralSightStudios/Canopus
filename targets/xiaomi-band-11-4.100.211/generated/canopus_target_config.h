#ifndef CANOPUS_TARGET_CONFIG_H
#define CANOPUS_TARGET_CONFIG_H

#include <stdint.h>

#define CANOPUS_TARGET_ID "xiaomi-band-11-4.100.211"
#define CANOPUS_TARGET_DEVICE_MODEL "Xiaomi Band 11"
#define CANOPUS_TARGET_FIRMWARE_VERSION "4.100.211"
#define CANOPUS_TARGET_FIRMWARE_BUILD \
    "user-4.100.211-cn-202611301900"
#define CANOPUS_SUP_PLATFORM_COMPLETE 0
#define CANOPUS_SUP_CUSTOM_LOADER 1

/* Platform ABI incomplete: firmware call macros are withheld. */
#define CANOPUS_SUP_TARGET_ID CANOPUS_TARGET_ID
#define CANOPUS_SUP_FIRMWARE_SHA256_BYTES \
    { 0x88, 0xb1, 0x7b, 0xc5, 0xb6, 0xf7, 0x94, 0x29, \
      0x85, 0xb5, 0x94, 0x21, 0xff, 0x05, 0x21, 0xca, \
      0x37, 0xd1, 0x4d, 0x51, 0xb3, 0x88, 0xf0, 0xd8, \
      0xad, 0x1e, 0xc2, 0x93, 0x2e, 0x61, 0x12, 0x6b }

#endif
