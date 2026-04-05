#!/bin/sh
echo === device tests ===
echo test 1: write to /dev/null
echo vanishes > /dev/null
echo null_write=$?
echo test 2: read from /dev/null
cat /dev/null
echo null_read=$?
echo test 3: /dev listing
ls -l /dev
echo test 4: /dev/null discards
echo before
cat /dev/null
echo after
echo === done ===
