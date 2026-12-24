#!/bin/sh
# Rebuilds src/menu/RemixTouch.dex.inc after a change to RemixTouch.java. Only needed for that; the result is part of the source.
# usage: tools/build_menu_dex.sh ANDROID_JAR DEXER...
#   ANDROID_JAR  platforms/android-23 or later from the SDK
#   DEXER        "$SDK/build-tools/35.0.0/d8", or dalvik-exchange (Debian and Ubuntu)
set -e
jar=$1; shift; root=$(cd "$(dirname "$0")/.." && pwd); tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
javac -nowarn -source 8 -target 8 -bootclasspath "$jar" -d "$tmp/classes" "$root/src/menu/RemixTouch.java" 2>&1 | grep -v "^warning\|^[0-9]* warning" || true
case $1 in
  *d8*) "$@" --release --min-api 29 --lib "$jar" --output "$tmp" $(find "$tmp/classes" -name '*.class') ;;
  *) "$@" --dex --min-sdk-version=26 --output="$tmp/classes.dex" "$tmp/classes" ;;
esac
{ echo "// Built from RemixTouch.java by tools/build_menu_dex.sh."; od -An -v -tu1 -w32 "$tmp/classes.dex" | sed 's/  */,/g; s/^,//; s/$/,/'; } > "$root/src/menu/RemixTouch.dex.inc"
echo "$(wc -c < "$tmp/classes.dex") bytes of bytecode"
