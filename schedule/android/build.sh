#!/bin/sh
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
sdk=${ANDROID_HOME:-${ANDROID_SDK_ROOT:?set ANDROID_HOME to the Android SDK}}
tools="$sdk/build-tools/37.0.0"; api="$sdk/platforms/android-36/android.jar"
if [ -n "${JAVA_HOME:-}" ]; then PATH="$JAVA_HOME/bin:$PATH"; export PATH; fi
out="$root/build/android"; mkdir -p "$out"; work=$(mktemp -d "$out/assemble.XXXXXX")
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/classes" "$work/assets/web" "$work/dex"
for file in "$root"/web/*; do
 test -f "$file" || continue
 case "$file" in *.js|*.css|*.html|*.csv|*.png|*.webmanifest|*.wasm) cp "$file" "$work/assets/web/";; esac
done
cp "$root/android/AndroidManifest.xml" "$work/AndroidManifest.xml"
case "${1:-release}" in
 debug) sed -i 's/<application /<application android:debuggable="true" /' "$work/AndroidManifest.xml"; dest=schedule-test.apk;;
 release) dest=schedule.apk;;
 *) exit 2;;
esac
"$tools/aapt2" link -I "$api" --manifest "$work/AndroidManifest.xml" -A "$work/assets" -o "$work/app.apk"
javac --release 8 -encoding UTF-8 -Xlint:-options -nowarn -cp "$api" -d "$work/classes" "$root/android/GarageActivity.java"
jar cf "$work/classes.jar" -C "$work/classes" .
java -Xmx256m -cp "$tools/lib/d8.jar" com.android.tools.r8.D8 --release --min-api 24 --lib "$api" --output "$work/dex" "$work/classes.jar"
(cd "$work/dex" && zip -q -X "$work/app.apk" classes.dex)
"$tools/zipalign" -f 4 "$work/app.apk" "$work/aligned.apk"
# a throwaway key, made once in build/: Android installs a later build over an earlier one only with the same key
keydir="$root/build/android-key"; mkdir -p -m700 "$keydir"
key="$keydir/android-local.p12"
if [ ! -f "$key" ]; then (umask 077; keytool -genkeypair -noprompt -storetype PKCS12 -keystore "$key.new" -storepass android -keypass android -alias schedule -keyalg RSA -keysize 2048 -validity 10000 -dname 'CN=Schedule Local'); mv "$key.new" "$key"; fi
java -Xmx128m -jar "$tools/lib/apksigner.jar" sign --ks "$key" --ks-pass pass:android --v4-signing-enabled false --out "$work/signed.apk" "$work/aligned.apk"
java -Xmx128m -jar "$tools/lib/apksigner.jar" verify "$work/signed.apk"
mv "$work/signed.apk" "$out/$dest"
echo "$out/$dest"
