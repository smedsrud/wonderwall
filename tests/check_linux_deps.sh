#!/bin/sh
# Checks that a Linux build runs on older systems: it may ask for no glibc
# newer than MAX (e.g. 2.35 for Ubuntu 22.04) and needs no libstdc++.
# usage: check_linux_deps.sh PROGRAM MAX
set -eu
program=$1
max=$2
needed=$(objdump -T "$program" | grep -o 'GLIBC_[0-9.]*' | sed 's/GLIBC_//' | sort -uV | tail -n 1)
echo "$program: needs glibc $needed (allowed: $max)"
echo "libraries: $(objdump -p "$program" | awk '/NEEDED/ {print $2}' | tr '\n' ' ')"
if [ "$(printf '%s\n%s\n' "$needed" "$max" | sort -V | tail -n 1)" != "$max" ]; then
    echo "FAIL: needs glibc $needed, newer than $max" >&2
    exit 1
fi
if objdump -p "$program" | grep -q 'NEEDED.*libstdc++'; then
    echo "FAIL: needs libstdc++ (link it in with -static-libstdc++)" >&2
    exit 1
fi
echo "PASS"
