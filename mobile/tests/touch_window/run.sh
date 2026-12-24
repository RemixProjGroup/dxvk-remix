#!/bin/sh
# Needs a JDK. usage: tests/touch_window/run.sh
set -e
here=$(cd "$(dirname "$0")" && pwd); root=$here/../..; tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
home=${JAVA_HOME:-$(dirname "$(dirname "$(readlink -f "$(command -v javac)")")")}
javac -nowarn -d "$tmp" $(find "$here" -name '*.java') "$root/src/menu/RemixTouch.java"
c++ -std=c++17 -DREMIX_MOBILE_JNI_TEST -I"$root/src/menu" -I"$home/include" -I"$home/include/linux" "$here/main.cpp" "$root/src/menu/touch_android.cpp" -o "$tmp/test" -L"$home/lib/server" -ljvm -ldl -rdynamic -Wl,-rpath,"$home/lib/server"
"$tmp/test" "$tmp"
