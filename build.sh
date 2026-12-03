#!/bin/sh
# Garage for Android.
#   sh build.sh        build/garage-unsigned.apk: the same bytes from any folder, with the tool versions below
#   sh build.sh sign   also build/garage.apk, signed with a throwaway key made in build/ (to install it on your own phone)
# Everything it compiles is in this folder; it downloads nothing. The tools come from outside, by these variables:
#   ANDROID_HOME       an Android SDK with build-tools 37.0.0, platform android-36 and ndk/30.0.16248370 (required)
#   ANDROID_NDK_HOME   the NDK, if it is somewhere else
#   JAVA_HOME          a JDK 17; without it, the javac on the PATH
#   JOBS               how many files to compile at once (4)
# and cmake, ninja and python3 from the PATH.
set -eu
root=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
case "$root${ANDROID_HOME:-}" in *' '*) echo "build.sh needs a folder, and an ANDROID_HOME, without a space in its name" >&2; exit 2 ;; esac
sign=
case "${1:-}" in
    '') ;;
    sign) sign=1 ;;
    *) echo "usage: build.sh [sign]" >&2; exit 2 ;;
esac
sdk=${ANDROID_HOME:?set ANDROID_HOME to an Android SDK}
ndk=${ANDROID_NDK_HOME:-"$sdk/ndk/30.0.16248370"}
tools="$sdk/build-tools/37.0.0"
android="$sdk/platforms/android-36/android.jar"
toolchain="$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin"
third="$root/third_party"
sdl="$third/SDL3-3.4.18"
sqlite="$third/sqlite-3.54.1"
out=${OUT:-"$root/build"}
name=${APK:-garage}
[ -z "${JAVA_HOME:-}" ] || PATH="$JAVA_HOME/bin:$PATH"
export PATH
for tool in javac java jar python3 cmake ninja; do
    command -v "$tool" > /dev/null || { echo "Missing build tool: $tool" >&2; exit 1; }
done
for file in "$android" "$tools/aapt2" "$tools/lib/d8.jar" "$tools/lib/apksigner.jar" "$tools/zipalign" "$toolchain/clang"; do
    [ -r "$file" ] || { echo "Missing: $file" >&2; exit 1; }
done
mkdir -p "$out"
work=$(mktemp -d "$out/assemble.XXXXXX")
trap 'rm -rf -- "$work"' EXIT
mkdir -p "$work/classes" "$work/assets" "$work/dex"

# ---- the native libraries. No file name compiled in says where the sources were.
sdl_maps="-ffile-prefix-map=$sdl=sdl -ffile-prefix-map=$out=build"
maps="$sdl_maps -ffile-prefix-map=$root=garage"
for abi in arm64-v8a armeabi-v7a; do
    b="$out/sdl-$abi"
    [ -f "$b/libSDL3.so" ] && continue
    echo "SDL for $abi"
    cmake -S "$sdl" -B "$b" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$ndk/build/cmake/android.toolchain.cmake" \
        -DANDROID_ABI="$abi" -DANDROID_PLATFORM=21 -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_FLAGS="$sdl_maps" -DCMAKE_CXX_FLAGS="$sdl_maps" \
        -DSDL_SHARED=ON -DSDL_STATIC=OFF -DSDL_TEST_LIBRARY=OFF -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF > "$b.cmake.log" 2>&1 || { tail -20 "$b.cmake.log"; exit 1; }
    ninja -C "$b" -j "${JOBS:-4}" > "$b.ninja.log" 2>&1 || { tail -30 "$b.ninja.log"; exit 1; }
done
# SQLite reads any file a person picks: its full-text, R-tree and math functions are in, loading code from a file is out.
sqlite_flags="-DSQLITE_USE_URI=1 -DSQLITE_THREADSAFE=1 -DSQLITE_DQS=0 -DSQLITE_OMIT_LOAD_EXTENSION -DSQLITE_DEFAULT_MEMSTATUS=0 \
-DSQLITE_ENABLE_FTS4 -DSQLITE_ENABLE_FTS5 -DSQLITE_ENABLE_RTREE -DSQLITE_ENABLE_MATH_FUNCTIONS -DSQLITE_TEMP_STORE=3"
strict="-std=c23 -D_GNU_SOURCE -O2 -ffp-contract=off -fPIC -Wall -Wextra -Werror"
link="-Wl,-z,defs,-z,max-page-size=16384,--build-id=none"
for abi in arm64-v8a armeabi-v7a; do
    case "$abi" in arm64-v8a) cc="$toolchain/aarch64-linux-android24-clang" ;; *) cc="$toolchain/armv7a-linux-androideabi24-clang" ;; esac
    lib="$work/lib/$abi"
    obj="$work/obj-$abi"
    mkdir -p "$lib" "$obj"
    if [ ! -f "$out/sqlite3-$abi.o" ] || [ "$sqlite/sqlite3.c" -nt "$out/sqlite3-$abi.o" ]; then
        "$cc" -O2 -fPIC -w $maps $sqlite_flags -c "$sqlite/sqlite3.c" -o "$obj/sqlite3.o"
        mv -f "$obj/sqlite3.o" "$out/sqlite3-$abi.o"
    fi
    "$cc" $strict $maps -I"$sdl/include" -I"$sqlite" -I"$root/mathkit" -c "$root/viewer/viewer_glue.c" -o "$obj/glue.o"
    "$cc" $strict $maps -I"$sdl/include" -c "$root/viewer/view.c" -o "$obj/view.o"
    "$cc" -shared "$obj/glue.o" "$obj/view.o" "$out/sqlite3-$abi.o" -L"$out/sdl-$abi" -lSDL3 -llog -landroid -lm \
        -Wl,-soname,libmain.so $link -o "$lib/libmain.so"
    for part in recorder jni; do
        "$cc" $strict -fvisibility=hidden $maps -I"$root/mathkit" -c "$root/recorder/$part.c" -o "$obj/rec-$part.o"
    done
    "$cc" -shared "$obj/rec-recorder.o" "$obj/rec-jni.o" -lm -Wl,-soname,librecorder.so $link -o "$lib/librecorder.so"
    "$toolchain/llvm-strip" --strip-unneeded -o "$lib/libSDL3.so" "$out/sdl-$abi/libSDL3.so"
    "$toolchain/llvm-strip" --strip-unneeded "$lib/libmain.so" "$lib/librecorder.so"
done

# ---- the Java, the pages, the manifest
javac --release 8 -nowarn -encoding UTF-8 -Xlint:-options -cp "$android" -d "$work/classes" \
    "$sdl"/android-project/app/src/main/java/org/libsdl/app/*.java "$root"/android/java/org/jste/*/*.java "$root"/recorder/java/org/jste/recorder/*.java \
    2> "$work/javac.log" || { cat "$work/javac.log" >&2; exit 1; }
jar cf "$work/classes.jar" -C "$work/classes" .
java -Xmx256m -cp "$tools/lib/d8.jar" com.android.tools.r8.D8 --release --min-api 24 --lib "$android" --output "$work/dex" "$work/classes.jar"
cp "$third/adwaita-fonts/AdwaitaMono-Regular.ttf" "$third/adwaita-fonts/AdwaitaMono-Bold.ttf" "$work/assets/"
python3 -B "$root/web/build-web.py" "$work/assets/web"
version=$(cat "$root/VERSION")
code=$(echo "$version" | { IFS=. read -r a b c; echo $((a * 10000 + b * 100 + c)); })
sed -e "s/@VERSION@/$version/" -e "s/@CODE@/$code/" "${MANIFEST:-$root/android/AndroidManifest.xml}" > "$work/AndroidManifest.xml"
"$tools/aapt2" compile --dir "$root/android/res" -o "$work/res.zip"
"$tools/aapt2" link --manifest "$work/AndroidManifest.xml" -I "$android" -A "$work/assets" -o "$work/linked.apk" "$work/res.zip"
python3 -B "$root/android/pack.py" "$work/packed.apk" "$work/linked.apk" "$work/dex/classes.dex" "$work/lib"
"$tools/zipalign" -f -P 16 4 "$work/packed.apk" "$work/unsigned.apk"
mv -f "$work/unsigned.apk" "$out/$name-unsigned.apk"
(cd "$out" && sha256sum "$name-unsigned.apk")

# ---- a key for your own phone only: made once, never leaves build/
[ -n "$sign" ] || exit 0
key="$out/throwaway-key.p12"
[ -f "$key" ] || keytool -genkeypair -noprompt -storetype PKCS12 -keystore "$key" -storepass android -keypass android -alias garage \
    -keyalg RSA -keysize 2048 -validity 10000 -dname 'CN=Garage built from source' 2> /dev/null
java -Xmx128m -jar "$tools/lib/apksigner.jar" sign --ks "$key" --ks-pass pass:android --v4-signing-enabled false \
    --out "$work/signed.apk" "$out/$name-unsigned.apk"
java -Xmx128m -jar "$tools/lib/apksigner.jar" verify "$work/signed.apk"
mv -f "$work/signed.apk" "$out/$name.apk"
echo "$out/$name.apk"
