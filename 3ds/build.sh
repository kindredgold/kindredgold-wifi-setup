#!/bin/bash
# Builds kg_wifi_setup.3dsx. Needs devkitARM and libctru (devkitPro, 3ds-dev) in $DEVKITPRO (default /opt/devkitpro),
# for example in the devkitpro/devkitarm Docker image:
#   docker run --rm -v "$PWD":/src devkitpro/devkitarm bash /src/3ds/build.sh /src/kg_wifi_setup.3dsx
# usage: bash 3ds/build.sh OUT.3dsx
set -euo pipefail
OUT=$(realpath -m "$1")
HERE=$(cd "$(dirname "$0")" && pwd)
DKP=${DEVKITPRO:-/opt/devkitpro}
export PATH=$DKP/devkitARM/bin:$DKP/tools/bin:$PATH
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
ARCH="-march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft"
CFLAGS="$ARCH -O2 -Wall -Wextra -ffunction-sections -D__3DS__ -I$DKP/libctru/include -I$HERE/../common"
for f in "$HERE/source/main.c" "$HERE/../common/kg_slot.c" "$HERE/../common/kg_nwm.c"; do
    arm-none-eabi-gcc $CFLAGS -c "$f" -o "$W/$(basename "$f" .c).o"
done
arm-none-eabi-gcc -specs=3dsx.specs $ARCH -Wl,--gc-sections "$W"/*.o -L"$DKP/libctru/lib" -lctru -lm -o "$W/kg_wifi_setup.elf"
smdhtool --create "Kindred Gold Wi-Fi setup" "3DS: Wi-Fi firmware into your ROM" "Kindred Gold" \
    "$DKP/libctru/default_icon.png" "$W/kg_wifi_setup.smdh"
3dsxtool "$W/kg_wifi_setup.elf" "$OUT" --smdh="$W/kg_wifi_setup.smdh"
sha256sum "$OUT"
