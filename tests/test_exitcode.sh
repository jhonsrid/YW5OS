#!/bin/sh
echo === exit code tests ===
echo test 1: success
echo hello > /tmp_exittest
cat /tmp_exittest
echo exit=$?
echo test 2: failure
cat /nonexistent_file
echo exit=$?
echo test 3: rm
rm /tmp_exittest
echo exit=$?
rm /nonexistent_file
echo exit=$?
echo === done ===
