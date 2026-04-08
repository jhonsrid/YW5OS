#!/bin/bash
# runtests.sh - Run yw5os test suite in QEMU and check results
set -e

QEMU="qemu-system-i386"
KERNEL="kernel.elf"
FSIMG="fs.img"
TIMEOUT=30

echo "Running yw5os tests..."

OUTPUT=$(printf 'runtests\n' | (sleep 2; cat) | \
    timeout $TIMEOUT $QEMU \
    -machine pc -vga std -serial stdio -no-reboot \
    -monitor none -display none \
    -drive file=$FSIMG,format=raw,if=ide,index=0,media=disk \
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
