#!/bin/bash
# Tests the detection and the patcher on a PC, then checks the patched games with aapt, zipalign and apksigner.
# usage: test/run_tests.sh LIBRARY.so    Set ANDROID_JAR, and have the SDK's build-tools on PATH.
set -e
library=$(readlink -f "$1")
cd "$(dirname "$0")/.."
jar=${ANDROID_JAR:-/usr/lib/android-sdk/platforms/android-23/android.jar}
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT

manifest() { # folder, package attributes, inside of <application>
  mkdir -p "$t/$1"
  cat > "$t/$1/AndroidManifest.xml" <<XML
<manifest xmlns:android="http://schemas.android.com/apk/res/android" package="com.sample.game" android:versionCode="7" $2>
<uses-sdk android:minSdkVersion="21" android:targetSdkVersion="33"/><application android:label="Sample" android:hasCode="false" android:extractNativeLibs="false">$3</application></manifest>
XML
}
mkdir -p "$t/res/values"
echo '<resources><string name="hello">hello</string></resources>' > "$t/res/values/strings.xml"
sample() { # name, content folder
  aapt package -f -M "$t/m-$1/AndroidManifest.xml" -S "$t/res" -I "$jar" -F "$t/$1-raw.apk" -0 so "$2" > /dev/null
  zipalign -f 4 "$t/$1-raw.apk" "$t/$1-aligned.apk"
  apksigner sign --ks "$t/o.p12" --ks-pass pass:123456 --out "$t/$1.apk" "$t/$1-aligned.apk"
}
keytool -genkeypair -keystore "$t/o.p12" -storepass 123456 -alias a -keyalg RSA -keysize 2048 -dname CN=original -validity 1000 2> /dev/null
keytool -genkeypair -keystore "$t/k.p12" -storepass 123456 -alias k -keyalg EC -groupname secp256r1 -dname CN=remix -validity 1000 2> /dev/null
mkdir -p "$t/full/lib/arm64-v8a" "$t/full/lib/armeabi-v7a" "$t/full/assets/bin/Data" "$t/libs/lib/arm64-v8a" "$t/none/assets"
head -c 300000 /dev/urandom > "$t/full/lib/arm64-v8a/libunity.so"
head -c 90001 /dev/urandom > "$t/full/lib/arm64-v8a/libil2cpp.so"
cp "$t/full/lib/arm64-v8a/libunity.so" "$t/full/lib/armeabi-v7a/"
cp "$t/full/lib/arm64-v8a/"*.so "$t/libs/lib/arm64-v8a/"
echo hello > "$t/full/assets/bin/Data/level0"
echo hello > "$t/none/assets/x"
manifest m-plain 'android:versionName="1.2 ünï"' '<activity android:name=".Main"><intent-filter><action android:name="android.intent.action.MAIN"/><category android:name="android.intent.category.LAUNCHER"/></intent-filter></activity>'
manifest m-base '' '<meta-data android:name="com.android.graphics.injectLayers.enable" android:value="false"/><meta-data android:name="x" android:value="12"/>'
manifest m-split 'split="config.arm64_v8a"' ''
manifest m-pairip '' '<activity android:name="com.pairip.licensecheck.LicenseActivity"/>'
sample pairip "$t/none"; sample plain "$t/full"; sample base "$t/none"; sample split "$t/libs"

mkdir "$t/classes"
javac -nowarn -d "$t/classes" $(ls src/remixplus/mobile/app/{AntiCheat,GameFiles,ManifestEditor,ZipEditor,ApkSignature,Patcher}.java) test/PatcherTest.java
java -cp "$t/classes" PatcherTest "$t" "$library"

for f in out1/base out2/base out2/split_1; do
  apksigner verify --min-sdk-version 29 "$t/$f.apk"
  zipalign -c -p 4 "$t/$f.apk"
  echo "ok      $f.apk: signature and alignment"
done
added=$(diff <(aapt dump xmltree "$t/plain.apk" AndroidManifest.xml) <(aapt dump xmltree "$t/out1/base.apk" AndroidManifest.xml) || true)
[ "$(echo "$added" | grep -c '^>')" = 3 ] && ! echo "$added" | grep -q '^<' && echo "$added" | grep -q 'injectLayers.enable' && echo "$added" | grep -q '0xffffffff' && echo "ok      the manifest gained the flag and nothing else" || { echo "FAILED  manifest"; echo "$added"; exit 1; }
[ "$(aapt dump xmltree "$t/out2/base.apk" AndroidManifest.xml | grep -A1 'injectLayers' | grep -c 0xffffffff)" = 1 ] && [ "$(aapt dump xmltree "$t/out2/base.apk" AndroidManifest.xml | grep -c 'meta-data')" = 2 ] && echo "ok      an old flag that says no is replaced" || { echo "FAILED  old flag"; exit 1; }
aapt dump badging "$t/out1/base.apk" | grep -q "versionName='1.2 ünï'" && echo "ok      the version name is intact"
python3 - "$t/out1/base.apk" "$t/out2/split_1.apk" <<'PY'
import struct, sys, zipfile
for p in sys.argv[1:]:
    z = zipfile.ZipFile(p); assert z.testzip() is None; f = open(p, 'rb')
    for i in z.infolist():
        if i.filename.endswith('.so'):
            f.seek(i.header_offset + 26); n, e = struct.unpack('<HH', f.read(4))
            assert i.compress_type == 0 and (i.header_offset + 30 + n + e) % 16384 == 0, i.filename
    r = z.getinfo('resources.arsc'); f.seek(r.header_offset + 26); n, e = struct.unpack('<HH', f.read(4))
    assert r.compress_type == 0 and (r.header_offset + 30 + n + e) % 4 == 0
print('ok      libraries are aligned for phones with 16 KB pages, resources as Android 11 asks')
PY
# The whole app except its screen, with stand-in Android classes. JSON_JAR holds org.json, which Android has built in.
json=${JSON_JAR:-/usr/share/java/com.android.json.jar}
mkdir "$t/flow"
javac -nowarn -cp "$json" -d "$t/flow" $(find test/flow -name '*.java') $(ls src/remixplus/mobile/app/*.java | grep -v 'MainActivity\|Keys')
java -cp "$t/flow:$json" remixplus.mobile.app.FlowTest "$t"
echo "all app tests passed"
