#!/bin/sh
echo Building helloworld.c...
tcc /tests/helloworld.c -o /tests/hello -B/lib -lc -static -I/include
echo Running hello:
/tests/hello
echo Done.
