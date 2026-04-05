#!/bin/sh
echo === permission tests ===

echo test 1: default file perms
echo hello > /tmp_pt
ls -l /tmp_pt
echo $?

echo test 2: chmod 000 blocks read
chmod 000 /tmp_pt
cat /tmp_pt
echo read_blocked=$?

echo test 3: chmod 000 blocks write
echo nope >> /tmp_pt
echo write_blocked=$?

echo test 4: chmod 400 allows read
chmod 400 /tmp_pt
cat /tmp_pt
echo read_ok=$?

echo test 5: chmod 400 blocks write
echo nope >> /tmp_pt
echo write_blocked=$?

echo test 6: chmod 200 allows write
chmod 200 /tmp_pt
echo overwritten > /tmp_pt
echo write_ok=$?

echo test 7: chmod 200 blocks read
cat /tmp_pt
echo read_blocked=$?

echo test 8: chmod 644 restores
chmod 644 /tmp_pt
cat /tmp_pt
echo restored=$?

echo test 9: dir perms
mkdir /tmp_pd
ls -l /tmp_pd
echo $?

echo cleanup
rm /tmp_pt

echo === done ===
