#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
binary=$(mktemp /tmp/jkbms-framing.XXXXXX)
trap 'rm -f "$binary"' EXIT
c++ -std=c++11 -Wall -Wextra -Werror -I "$root/include" "$root/test/framing.cpp" -o "$binary"
"$binary"
c++ -std=c++11 -Wall -Wextra -Werror -I "$root/include" "$root/test/log-buffer.cpp" -o "$binary"
"$binary"
c++ -std=c++11 -Wall -Wextra -Werror -I "$root/include" "$root/test/local-status.cpp" -o "$binary"
"$binary"
