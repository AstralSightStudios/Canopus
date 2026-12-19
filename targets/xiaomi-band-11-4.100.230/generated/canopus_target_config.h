#ifndef CANOPUS_TARGET_CONFIG_H
#define CANOPUS_TARGET_CONFIG_H

#include <stdint.h>

#define CANOPUS_TARGET_ID "xiaomi-band-11-4.100.230"
#define CANOPUS_TARGET_DEVICE_MODEL "Xiaomi Band 11"
#define CANOPUS_TARGET_FIRMWARE_VERSION "4.100.230"
#define CANOPUS_TARGET_FIRMWARE_BUILD \
    "user-4.100.230-cn-202612072300"
#define CANOPUS_SUP_PLATFORM_COMPLETE 0
#define CANOPUS_SUP_CUSTOM_LOADER 1

/* Platform ABI incomplete: firmware call macros are withheld. */
#define CANOPUS_SUP_TARGET_ID CANOPUS_TARGET_ID
#define CANOPUS_SUP_FIRMWARE_SHA256_BYTES \
    { 0x44, 0x38, 0x8c, 0x5a, 0xfa, 0xc1, 0x38, 0x17, \
      0x67, 0xab, 0xd2, 0xc5, 0xe7, 0x26, 0x05, 0xcb, \
      0x78, 0xb3, 0x69, 0x7d, 0x9a, 0x81, 0x22, 0x33, \
      0xd8, 0xf8, 0x93, 0x69, 0x95, 0x3c, 0x5f, 0x7c }

#endif
