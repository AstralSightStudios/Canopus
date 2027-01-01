# Host tests for the Canopus portable C runtime.
#
# Compiles the target-independent runtime + tests with the host clang.
# The runtime must also compile cleanly for arm-none-eabi; see
# tools/canopus-core later for the cross-check.

CC ?= clang
CFLAGS ?= -std=c11 -Wall -Wextra -Werror -g -O0

INC = -I. -I../../sdk/c -I../../runtime/lifecycle -I../../runtime/resources \
      -I../../runtime/diagnostics -I../../runtime/control -I../../runtime/module \
      -I../../runtime/loader -I../../runtime/hook \
      -I../../modules/examples/hello -I../../manager/protocol -I../../manager/storage \
      -I../../manager/ui -I../../manager/service -I../../manager/client \
      -I../../manager/native-app -I../../manager/package \
      -I../../tests/host \
      -I../../runtime/ui -I../../runtime/app -I../../manager/target \
      -I../../third_party/sha256
override CFLAGS += -DCANOPUS_HOST=1
ifeq ($(shell uname -s),Linux)
# glibc hides nanosleep, lstat and SSIZE_MAX under strict C11.
override CFLAGS += -D_DEFAULT_SOURCE
endif

# Bare-metal portable sources (freestanding, no libc) — the cross-thumb
# sanity build checks exactly these.
PORTABLE_SRCS = \
	../../runtime/control/canopus_control.c \
	../../runtime/lifecycle/canopus_lifecycle.c \
	../../runtime/resources/canopus_resource.c \
	../../runtime/diagnostics/canopus_diagnostics.c \
	../../runtime/module/canopus_module.c \
	../../runtime/loader/canopus_arm_reloc.c \
	../../runtime/loader/canopus_elf32_loader.c \
	../../runtime/hook/canopus_hook.c \
	../../manager/protocol/canopus_protocol.c \
	../../manager/client/canopus_client.c \
	../../manager/service/canopus_supervisor.c \
	../../manager/service/canopus_supervisor_boot.c \
	../../manager/service/canopus_supervisor_upload.c \
	../../third_party/sha256/sha256.c \
	../../manager/service/canopus_supervisor_connect.c \
	../../manager/service/canopus_supervisor_services.c \
	../../manager/package/canopus_installer_bundle.c \
	../../runtime/i18n/canopus_catalog.c \
	../../manager/ui/canopus_i18n.c \
	../../manager/ui/canopus_manager.c \
	../../manager/ui/canopus_manager_native.c \
	../../manager/native-app/canopus_manager_app.c \
	../../runtime/app/canopus_app.c \
	../../runtime/ui/canopus_ui.c \
	../../manager/target/canopus_ordered_list.c

# Host test build additionally links the libc-dependent layers
# (storage, POSIX client adapter, fake target, hello module).
RUNTIME_SRCS = \
	$(PORTABLE_SRCS) \
	../../manager/storage/canopus_store.c \
	../../manager/client/canopus_client_posix.c \
	fake_target.c \
	../../modules/examples/hello/hello.c

TEST_SRCS = \
	main.c \
	test_abi.c \
	test_control.c \
	test_lifecycle.c \
	test_resources.c \
	test_diagnostics.c \
	test_hello_module.c \
	test_supervisor.c \
	test_manager_ui.c \
	test_manager_native.c \
	test_manager_app.c \
	test_app_sdk.c \
	test_ui.c \
	test_client.c \
	test_supervisor_device.c \
	test_supervisor_update.c \
	test_supervisor_upload.c \
	test_supervisor_services.c \
	test_hook.c \
	test_installer_receipt.c \
	test_arm_reloc.c

BIN = canopus_host_tests
SLEEP_BIN = canopus_sleep_test
ELF_LOADER_HARNESS = elf_loader_harness
MODULE_ELF ?= ../../../Canopus-Module-BluetoothAudio/build/xiaomi-band-10-pro-3.101.036/bluetooth-audio.elf

.PHONY: all run clean cross-arm64 cross-thumb real-elf-loader

all: $(BIN) $(SLEEP_BIN)

$(BIN): $(RUNTIME_SRCS) $(TEST_SRCS) ../../sdk/c/canopus_abi.h ../../sdk/c/canopus_runtime.h ../../scripts/build_i18n_pack.py ../../manager/ui/canopus_i18n.h
	python3 ../../scripts/build_i18n_pack.py
	$(CC) $(CFLAGS) $(INC) $(RUNTIME_SRCS) $(TEST_SRCS) -o $(BIN)

run: $(BIN) $(SLEEP_BIN)
	$(abspath $(BIN))
	$(abspath $(SLEEP_BIN))

$(SLEEP_BIN): $(PORTABLE_SRCS) test_service_sleep.c
	$(CC) $(CFLAGS) -ffreestanding $(INC) $^ -o $@

$(ELF_LOADER_HARNESS): ../../runtime/loader/canopus_arm_reloc.c \
		../../runtime/loader/canopus_elf32_loader.c elf_loader_harness.c
	$(CC) $(CFLAGS) -I../../sdk/c -I../../runtime/loader $^ -o $@

real-elf-loader: $(ELF_LOADER_HARNESS)
	test -f $(MODULE_ELF)
	./$(ELF_LOADER_HARNESS) $(MODULE_ELF)

# Sanity: the bare-metal portable runtime must compile for the actual target
# profile (Cortex-M33 Thumb soft-float). Only compile+assemble, no link.
# Storage / POSIX client adapter / fake target need libc and are NOT part of
# this check.
cross-thumb:
	$(CC) --target=arm-none-eabi -mcpu=cortex-m33 -mthumb -mfloat-abi=soft \
		-ffreestanding -fno-common -fno-builtin -fno-stack-protector \
		-fno-unwind-tables -fno-asynchronous-unwind-tables -Os -Wall -Wextra -Werror \
		-DCANOPUS_HOST=1 $(INC) -c $(PORTABLE_SRCS)

clean:
	rm -f $(BIN) $(SLEEP_BIN) $(ELF_LOADER_HARNESS) *.o
