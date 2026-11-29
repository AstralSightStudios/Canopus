#ifndef CANOPUS_TARGET_CONFIG_H
#define CANOPUS_TARGET_CONFIG_H

#include <stdint.h>

#define CANOPUS_TARGET_ID "xiaomi-band-11-4.100.188"
#define CANOPUS_TARGET_DEVICE_MODEL "Xiaomi Band 11"
#define CANOPUS_TARGET_FIRMWARE_VERSION "4.100.188"
#define CANOPUS_TARGET_FIRMWARE_BUILD \
    "user-4.100.188-cn-202610212330"
#define CANOPUS_SUP_PLATFORM_COMPLETE 0
#define CANOPUS_SUP_CUSTOM_LOADER 1

/* Platform ABI incomplete: firmware call macros are withheld. */
#define CANOPUS_SUP_TARGET_ID CANOPUS_TARGET_ID
#define CANOPUS_SUP_FIRMWARE_SHA256_BYTES \
    { 0xd8, 0xc5, 0x17, 0xe3, 0xe9, 0xa7, 0x41, 0x48, \
      0x76, 0x49, 0x2e, 0x94, 0x0e, 0x3e, 0x9d, 0x5b, \
      0x19, 0xde, 0x35, 0x61, 0x9c, 0xea, 0xce, 0x1c, \
      0x07, 0x9e, 0x3e, 0x09, 0x74, 0x99, 0xe3, 0x25 }

#endif
