#!/bin/bash
# Fails if the NAND reader could send anything but its read-only commands.
# usage: bash nand_ro_check.sh arm7/source/nand_ro.c   (needs arm-none-eabi-gcc and arm-none-eabi-objcopy)
set -euo pipefail
SRC=$1
PREFIX=${PREFIX:-arm-none-eabi-}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
# 1. the command register is written in one place only, in Send(), after the allow list test
[ "$(grep -c 'T16(T_CMD) =' "$SRC")" = 1 ] || { echo "nand_ro: T_CMD written more than once"; exit 1; }
awk '/^static kg_u32 Send\(/,/^}/' "$SRC" | grep -q 'T16(T_CMD) = cmd;' || { echo "nand_ro: T_CMD written outside Send"; exit 1; }
awk '/^static kg_u32 Send\(/,/^}/' "$SRC" | grep -q 'kAllowed\[i\] == cmd' || { echo "nand_ro: no allow list test"; exit 1; }
# 2. the port written is always 1 (the eMMC), except the saved value restored at the end
[ "$(grep -c 'T16(T_PORTSEL) =' "$SRC")" = 3 ] || { echo "nand_ro: unexpected port writes"; exit 1; }
# 3. the compiled allow list holds only CMD0, 1, 2, 3, 7, 16 and 17 (none of them writes data)
"${PREFIX}gcc" -mthumb -mcpu=arm7tdmi -O2 -fdata-sections -ffunction-sections -c "$SRC" -o "$T/n.o"
"${PREFIX}objcopy" -O binary -j .rodata.kAllowed "$T/n.o" "$T/allow.bin"
words=$(od -An -v -tx2 "$T/allow.bin" | tr -s ' \n' ' ')
set -- $words
[ $# = 7 ] || { echo "nand_ro: $# commands in the allow list, 7 expected"; exit 1; }
names=""
for w in "$@"; do
    case $w in
        0300|0701|0602|0403|0507|0410|1c11) names="$names CMD$((0x$w & 0x3F))" ;;
        *) echo "nand_ro: command word $w not allowed"; exit 1 ;;
    esac
done
echo "nand_ro: allowed commands$names: read only"
