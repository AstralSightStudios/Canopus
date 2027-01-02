#ifndef CANOPUS_TARGET_CONFIG_H
#define CANOPUS_TARGET_CONFIG_H

#include <stdint.h>

#define CANOPUS_TARGET_ID "xiaomi-band-9-3.1.35"
#define CANOPUS_TARGET_DEVICE_MODEL "Xiaomi Band 9"
#define CANOPUS_TARGET_FIRMWARE_VERSION "3.1.35"
#define CANOPUS_TARGET_FIRMWARE_BUILD \
    "Oct 10 2026 16:23:30"
#define CANOPUS_SUP_PLATFORM_COMPLETE 0
#define CANOPUS_SUP_CUSTOM_LOADER 1
/* Static bring-up ABI only: restricted records are addresses,
 * not approvals. Do not ship this build as a production artifact. */
#define CANOPUS_SUP_STATIC_TEST_ABI 1

/* Platform ABI incomplete: firmware call macros are withheld. */
#define CANOPUS_SUP_TARGET_ID CANOPUS_TARGET_ID
#define CANOPUS_SUP_FIRMWARE_SHA256_BYTES \
    { 0x03, 0xe8, 0x38, 0x85, 0x7f, 0x68, 0xa9, 0x86, \
      0x88, 0x17, 0x30, 0x53, 0xc1, 0x99, 0x90, 0x57, \
      0x1c, 0x44, 0xa5, 0x61, 0xcb, 0xb9, 0x0d, 0x92, \
      0xa7, 0xfa, 0x79, 0x8c, 0x85, 0xa3, 0x25, 0x22 }

#endif
