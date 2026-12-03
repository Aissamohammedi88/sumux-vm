#!/usr/bin/env bash
# ============================================================================
#  SUMUX 1.0 — build & launch directly
#  Copyright (c) 2026 Aissa Mohammedi — Creator & Licensor
#
#  Usage:
#     ./build.sh                 # compile + run immediately (default)
#     ./build.sh --mode metal    # chrome render mode
#     ./build.sh --mode photo    # filmic render mode
#     ./build.sh --monitor       # launch interactive monitor after boot
#     ./build.sh --scan DIR      # scan DIR for ZIP/ISO/IMG media
#     ./build.sh --fixed-addr    # additionally build a fixed-address binary
#                                #   (linker script sumux.ld, [Tech #12])
#
#  Requirements: g++ >= 13 (C++23), zlib1g-dev (optional, auto-detected).
# ============================================================================
set -euo pipefail
cd "$(dirname "$0")"
SRC=src
OUT=bin
BIN="$OUT/sumux"

CXX="${CXX:-g++}"
STD=""
for cand in -std=c++23 -std=c++2b -std=c++20; do
    if echo 'int main(){return 0;}' | $CXX -x c++ $cand - -o /dev/null >/dev/null 2>&1; then
        STD=$cand; break
    fi
done
[[ -z "$STD" ]] && STD="-std=c++20"

WARN="-Wall -Wextra -Wshadow"
FLAGS="$STD $WARN -O2 -fno-exceptions -fno-rtti -pipe"   # [Tech #13 partial]
DEFS=""

# optional zlib -> smaller PNG (auto-detected)
ZLIB_H=""
for inc in /usr/include /usr/local/include; do
    [[ -f "$inc/zlib.h" ]] && ZLIB_H="$inc/zlib.h" && break
done
if [[ -n "$ZLIB_H" ]]; then
    echo "[build] zlib found at $ZLIB_H — compressed PNG output enabled"
    DEFS="-DSUMUX_HAVE_ZLIB"
    ZLIB_LINK="-lz"
else
    echo "[build] zlib NOT found — PNG stored-mode fallback (bigger files, still valid)"
    ZLIB_LINK=""
fi

echo "[build] $CXX $STD … compiling SUMUX"
mkdir -p "$OUT"
$CXX $FLAGS $DEFS \
     "$SRC/main.cpp" "$SRC/storage/media_detect.cpp" \
     -o "$BIN" $ZLIB_LINK

echo "[build] OK — $BIN"
echo "[build] launching SUMUX directly…"

# pass through every argument except our own --fixed-addr switch
LAUNCH_ARGS=()
for a in "$@"; do
    [[ "$a" == "--fixed-addr" ]] && continue
    LAUNCH_ARGS+=("$a")
done

"$BIN" "${LAUNCH_ARGS[@]:-}"

# optional fixed-address build ([Tech #12]) — deterministic virtual layout
for a in "$@"; do
    if [[ "$a" == "--fixed-addr" ]]; then
        echo "[build] fixed-address build (sumux.ld)…"
        $CXX $FLAGS $DEFS \
             "$SRC/main.cpp" "$SRC/storage/media_detect.cpp" \
             -Wl,-T,sumux.ld -Wl,--build-id=none \
             -o "$OUT/sumux-fixed" $ZLIB_LINK || echo "[build] linker script skipped (needs custom toolchain support)"
        break
    fi
done
