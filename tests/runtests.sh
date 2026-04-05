#!/bin/bash
# runtests.sh - Run yw5os test suite in QEMU and check results
set -e

QEMU="qemu-system-arm"
KERNEL="kernel.elf"
TIMEOUT=30

echo "Running yw5os tests..."

SDIMG="fs.img"

OUTPUT=$(printf 'runtests\n' | (sleep 2; cat) | \
    timeout $TIMEOUT $QEMU -machine raspi0 -serial null -serial stdio \
    -monitor none -display none \
    -drive file=$SDIMG,format=raw,if=sd \
    -kernel $KERNEL 2>&1 || true)

echo "$OUTPUT"
echo ""

if echo "$OUTPUT" | grep -q "ALL TESTS PASSED"; then
    echo "==> Tests passed."
    exit 0
elif echo "$OUTPUT" | grep -q "SOME TESTS FAILED"; then
    echo "==> Tests FAILED!"
    exit 1
else
    echo "==> Tests did not complete (timeout or crash)."
    exit 1
fi
