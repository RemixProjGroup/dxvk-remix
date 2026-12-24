#!/bin/bash
# Builds the installer app.
# usage: app/build_apk.sh LIBRARIES KEYSTORE PASSWORD OUTPUT.apk
#   LIBRARIES  a folder with arm64-v8a/libRemixPlusMobile.so and armeabi-v7a/libRemixPlusMobile.so
#   KEYSTORE   a PKCS12 file with one key. Every update needs the same one. Without the file, a new key is made there.
# ANDROID_JAR is a platform's android.jar. The SDK's build-tools have to be on PATH, or Debian's aapt, zipalign, apksigner and dalvik-exchange.
set -e
libraries=$(readlink -f "$1"); key=$(readlink -f "$2"); password=$3; output=$(readlink -f "$4")
cd "$(dirname "$0")"
jar=${ANDROID_JAR:-/usr/lib/android-sdk/platforms/android-23/android.jar}
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT

mkdir -p "$t/classes" "$t/apk/lib"
javac -nowarn -source 8 -target 8 -bootclasspath "$jar" -d "$t/classes" $(find src -name '*.java')
if command -v d8 > /dev/null; then
  d8 --release --min-api 29 --lib "$jar" --output "$t/apk" $(find "$t/classes" -name '*.class')
else
  dalvik-exchange --dex --min-sdk-version=26 --output="$t/apk/classes.dex" "$t/classes"
fi
for abi in arm64-v8a armeabi-v7a; do
  mkdir "$t/apk/lib/$abi"
  cp "$libraries/$abi/libRemixPlusMobile.so" "$t/apk/lib/$abi/"
done
aapt package -f -M AndroidManifest.xml -S res -A assets -I "$jar" -F "$t/raw.apk" "$t/apk"
zipalign -f 4 "$t/raw.apk" "$t/aligned.apk"
if [ ! -f "$key" ]; then
  keytool -genkeypair -keystore "$key" -storetype PKCS12 -storepass "$password" -alias remix -keyalg RSA -keysize 3072 -dname "CN=Remix Plus Mobile" -validity 10000
fi
apksigner sign --ks "$key" --ks-pass "pass:$password" --v1-signing-enabled false --out "$output" "$t/aligned.apk"
rm -f "$output.idsig"
apksigner verify --min-sdk-version 29 "$output"
echo "$output"
