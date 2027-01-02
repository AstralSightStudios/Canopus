#!/bin/sh
# Build the exact-target NSH/mw stage-1/stage-2 bootstrap resources.
# The target-local loader profile is the only source of firmware addresses.
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
MODE=stage
if [ "${1:-}" = "--host-check" ]; then
    MODE=host-check
    shift
fi
TARGET_ID=${1:-xiaomi-band-9-pro-3.1.175}
if [ "$MODE" = host-check ]; then
    SUPERVISOR=${2:?usage: build_band9_bootstrap.sh --host-check target-id exact-target-et-rel [output-dir]}
    OUT=${3:-"/tmp/canopus-band9-host-check-$TARGET_ID"}
    STAGE_ROOT=
else
    OUT=${2:-"$ROOT/watchfaces/canopus-installer/build/$TARGET_ID"}
    SUPERVISOR="$OUT/canopus_supervisor.elf"
    STAGE_ROOT=${CANOPUS_INSTALLER_STAGE_ROOT:-"$ROOT/watchfaces/canopus-installer"}
fi
PROFILE="$ROOT/targets/$TARGET_ID/loader/bootstrap.toml"
TARGET_TOML="$ROOT/targets/$TARGET_ID/target.toml"
# Runtime build.prop token this target binds to (3.1.35 OTA still reports 3.1.32).
FIRMWARE_VERSION=$(python3 -c "import sys,tomllib;print(tomllib.load(open(sys.argv[1],'rb'))['firmware_version'])" "$TARGET_TOML")
CONFIG="$OUT/canopus_band9_loader_config.h"
CC=${CC:-clang}
CANOPUS=${CANOPUS_CLI:-"$ROOT/target/debug/canopus"}

[ "$TARGET_ID" = "$(basename "$TARGET_ID")" ] || {
    echo "error: invalid target id: $TARGET_ID" >&2
    exit 1
}
if [ -f "$ROOT/targets/$TARGET_ID/loader/owned.toml" ]; then
    python3 "$ROOT/scripts/build_o66_installer.py" "$TARGET_ID" "$SUPERVISOR" "${STAGE_ROOT:-$OUT}"
    exit 0
fi

[ -f "$PROFILE" ] || {
    echo "error: target has no loader profile: $TARGET_ID" >&2
    exit 1
}
[ -f "$TARGET_TOML" ] || {
    echo "error: target has no target.toml: $TARGET_ID" >&2
    exit 1
}

mkdir -p "$OUT"
python3 "$ROOT/scripts/generate_band9_loader_config.py" \
    --profile "$PROFILE" --target-toml "$TARGET_TOML" \
    --header "$CONFIG"

[ -f "$SUPERVISOR" ] || {
    echo "error: build the exact-target supervisor first: $SUPERVISOR" >&2
    exit 1
}
[ -x "$CANOPUS" ] || {
    echo "error: Canopus CLI not found: $CANOPUS" >&2
    exit 1
}
"$CANOPUS" verify "$SUPERVISOR" \
    --target "$TARGET_ID" --targets-dir "$ROOT/targets"

PROFILE_LUA="$OUT/canopus_loader_profile.lua"
python3 "$ROOT/scripts/generate_band9_loader_config.py" \
    --profile "$PROFILE" --target-toml "$TARGET_TOML" \
    --lua "$PROFILE_LUA"

SIZE=$(wc -c < "$SUPERVISOR" | tr -d ' ')
FLAGS="--target=arm-none-eabi -mcpu=cortex-m33 -mthumb -mfloat-abi=soft"
COMMON="-ffreestanding -fPIC -fno-common -fno-builtin -fno-jump-tables -fno-stack-protector -fno-unwind-tables -fno-asynchronous-unwind-tables -fdata-sections -ffunction-sections -Os -Wall -Wextra -Werror"
INCLUDES="-I$ROOT/sdk/c -I$ROOT/runtime/loader -I$OUT"

# The profile generator refuses PENDING or incomplete profiles before any
# target address is compiled.
echo "[1/4] compile target-local stage 2 for $TARGET_ID"
$CC $FLAGS $COMMON $INCLUDES \
    -DCANOPUS_BAND9_SUPERVISOR_SIZE="$SIZE" \
    -c "$ROOT/manager/target/band9/canopus_band9_stage2.c" \
    -o "$OUT/stage2.o"
$CC $FLAGS $COMMON $INCLUDES \
    -c "$ROOT/runtime/loader/canopus_arm_reloc.c" \
    -o "$OUT/stage2-reloc.o"
$CC $FLAGS $COMMON $INCLUDES \
    -c "$ROOT/runtime/loader/canopus_elf32_loader.c" \
    -o "$OUT/stage2-elf.o"
ld.lld -static --gc-sections --oformat=binary \
    -T "$ROOT/scripts/canopus_band9_stage2.ld" -o "$OUT/stage2.bin" \
    "$OUT/stage2.o" "$OUT/stage2-reloc.o" "$OUT/stage2-elf.o"

STAGE2_SIZE=$(wc -c < "$OUT/stage2.bin" | tr -d ' ')
echo "[2/4] compile target-local stage 1"
$CC $FLAGS $COMMON $INCLUDES \
    -DCANOPUS_BAND9_STAGE2_SIZE="$STAGE2_SIZE" \
    -c "$ROOT/manager/target/band9/canopus_band9_stage1.c" \
    -o "$OUT/stage1.o"
ld.lld -static --gc-sections --oformat=binary \
    -T "$ROOT/scripts/canopus_band9_stage1.ld" -o "$OUT/stage1.bin" \
    "$OUT/stage1.o"

# Compile the mailbox veneer as a configuration check. The stage binaries use
# Lua mw writes for this veneer, so it is not linked into stage 1 or stage 2.
CAVE_RESULT=$(python3 - "$PROFILE" <<'PY'
import pathlib, sys, tomllib
with pathlib.Path(sys.argv[1]).open("rb") as stream:
    profile = tomllib.load(stream)
print(profile["stage0"]["result_word"])
PY
)
echo "[3/4] compile target-local mailbox veneer"
$CC $FLAGS $COMMON -DCANOPUS_BAND9_CAVE_RESULT="$CAVE_RESULT" \
    -c "$ROOT/manager/target/band9/canopus_band9_cave.S" \
    -o "$OUT/canopus_band9_cave.o"

if [ "$MODE" = stage ]; then
    python3 "$ROOT/tools/band9-stage1-lua.py" "$OUT/stage1.bin" \
        "$OUT/canopus_stage1.lua"
    mkdir -p "$STAGE_ROOT"
    # The installer UI is shared by the whole family; the only target-specific
    # value in it is TARGET_ID, which selects the staged profile below.
    sed -e "s/@TARGET_ID@/$TARGET_ID/g" -e "s/@FIRMWARE_VERSION@/$FIRMWARE_VERSION/g" \
        "$ROOT/watchfaces/canopus-installer-prod/xiaomi-band-9/main.lua.in" \
        > "$STAGE_ROOT/main.lua"
    PROFILE_STAGE="$STAGE_ROOT/canopus_loader_profile-$TARGET_ID.bin"
    STAGE1_STAGE="$STAGE_ROOT/canopus_stage1-$TARGET_ID.bin"
    STAGE2_STAGE="$STAGE_ROOT/canopus_stage2-$TARGET_ID.bin"
    SUPERVISOR_STAGE="$STAGE_ROOT/canopus_supervisor-$TARGET_ID.bin"
    cp "$PROFILE_LUA" "$PROFILE_STAGE.tmp.$$"
    cp "$OUT/canopus_stage1.lua" "$STAGE1_STAGE.tmp.$$"
    cp "$OUT/stage2.bin" "$STAGE2_STAGE.tmp.$$"
    cp "$SUPERVISOR" "$SUPERVISOR_STAGE.tmp.$$"
    mv "$PROFILE_STAGE.tmp.$$" "$PROFILE_STAGE"
    mv "$STAGE1_STAGE.tmp.$$" "$STAGE1_STAGE"
    mv "$STAGE2_STAGE.tmp.$$" "$STAGE2_STAGE"
    mv "$SUPERVISOR_STAGE.tmp.$$" "$SUPERVISOR_STAGE"
    rm -f "$STAGE_ROOT/canopus_loader_profile-$TARGET_ID.lua" \
          "$STAGE_ROOT/canopus_stage1-$TARGET_ID.lua"
    rm -rf "$STAGE_ROOT/targets/$TARGET_ID"
    rmdir "$STAGE_ROOT/targets" 2>/dev/null || true
    echo "[4/4] staged complete flat target-local bootstrap"
else
    python3 "$ROOT/tools/band9-stage1-lua.py" "$OUT/stage1.bin" \
        "$OUT/canopus_stage1.lua"
    echo "[4/4] host-check artifacts retained in $OUT; nothing staged"
fi
echo "target=$TARGET_ID stage1=$(wc -c < "$OUT/stage1.bin" | tr -d ' ') bytes stage2=$STAGE2_SIZE bytes et_rel=$SIZE bytes"
