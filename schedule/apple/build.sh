#!/bin/sh
# Uses stock Xcode, the SDK SQLite library and the shared C server. No generated Xcode project or package manager.
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
platform=${1:-macosx}; mode=${2:-release}; arch=$(uname -m)
case "$platform" in
 macosx) target="$arch-apple-macos13"; ui=AppKit;;
 iphonesimulator) target="$arch-apple-ios16.0-simulator"; ui=UIKit;;
 iphoneos) target=arm64-apple-ios16.0; ui=UIKit;;
 *) exit 2;;
esac
case "$mode" in release) test_flag=; suffix=;; test) test_flag=-DSCHEDULE_ACCEPTANCE; suffix=.test;; *) exit 2;; esac
out="$root/build/apple/$platform-$mode"; mkdir -p "$out"; app="$out/Schedule.app"
if [ "$platform" = macosx ]; then bin="$app/Contents/MacOS"; res="$app/Contents/Resources"; plist="$app/Contents/Info.plist"; else bin="$app";res="$app";plist="$app/Info.plist";fi
mkdir -p "$bin" "$res/web";sdk=$(xcrun --sdk "$platform" --show-sdk-path)
python3 "$root/embed.py" "$root/schema.sql" "$out/schema.inc" garage_schema
for f in server store backup can/capture can/frame; do
 name=$(basename "$f");xcrun clang -target "$target" -isysroot "$sdk" -std=c2x -O2 -ffp-contract=off -D_DARWIN_C_SOURCE -I"$root" -I"$out" -c "$root/$f.c" -o "$out/$name.o"
done
xcrun clang -target "$target" -isysroot "$sdk" -fobjc-arc -fblocks $test_flag "$root/apple/Schedule.m" "$out"/server.o "$out"/store.o "$out"/backup.o "$out"/capture.o "$out"/frame.o -framework "$ui" -framework Foundation -framework WebKit -lsqlite3 -o "$bin/Schedule"
for src in "$root"/web/*; do
 [ -f "$src" ] || continue; case "$src" in *.js|*.html|*.css|*.png|*.csv|*.webmanifest|*.wasm) cp "$src" "$res/web/";; esac
done
if [ "$mode" = test ]; then cp "$root/apple/testflow.js" "$res/testflow.js";fi
python3 - "$plist" "$platform" "$suffix" <<'PY'
import os,plistlib,sys
path,target,suffix=sys.argv[1:]
d=dict(CFBundleName="Schedule",CFBundleDisplayName="Schedule",CFBundleIdentifier="org.jste.schedule"+suffix,CFBundleExecutable="Schedule",CFBundlePackageType="APPL",CFBundleInfoDictionaryVersion="6.0",CFBundleShortVersionString="0.3.1",CFBundleVersion="301",NSLocalNetworkUsageDescription="Connect to your selected garage and CAN receiver on the home network.",NSAppTransportSecurity=dict(NSAllowsLocalNetworking=True,NSAllowsArbitraryLoadsInWebContent=True))
if target=="macosx":d.update(LSMinimumSystemVersion="13.0",NSHighResolutionCapable=True,NSPrincipalClass="NSApplication")
else:d.update(MinimumOSVersion="16.0",UIDeviceFamily=[1,2],UILaunchScreen={},CFBundleSupportedPlatforms=["iPhoneSimulator" if target=="iphonesimulator" else "iPhoneOS"],UISupportedInterfaceOrientations=["UIInterfaceOrientationPortrait","UIInterfaceOrientationLandscapeLeft","UIInterfaceOrientationLandscapeRight"],LSRequiresIPhoneOS=True)
if target=="iphoneos":d["CFBundleIdentifier"]=os.environ.get("SCHEDULE_APPLE_BUNDLE_ID","org.jste.schedule")+suffix
with open(path,"wb") as f:plistlib.dump(d,f)
PY
if [ "$platform" != iphoneos ]; then codesign --force --sign - "$app";codesign --verify "$app";fi
if [ "$platform" = iphoneos ] && [ -n "${SCHEDULE_APPLE_PROFILE:-}" ]; then
    : "${SCHEDULE_APPLE_IDENTITY:?Set the signing identity that matches the profile}"
    cp "$SCHEDULE_APPLE_PROFILE" "$app/embedded.mobileprovision"
    security cms -D -i "$app/embedded.mobileprovision" > "$out/profile.plist"
    python3 - "$out/profile.plist" "$plist" "$out/entitlements.plist" <<'PY'
import fnmatch,plistlib,sys
profile,info,target=sys.argv[1:]
with open(profile,"rb") as f: p=plistlib.load(f)
with open(info,"rb") as f: bundle=plistlib.load(f)["CFBundleIdentifier"]
allowed=p["Entitlements"]
ident=p["ApplicationIdentifierPrefix"][0]+"."+bundle
if not fnmatch.fnmatchcase(ident,allowed["application-identifier"]):raise SystemExit("Provisioning profile does not match the bundle identifier")
ent={"application-identifier":ident,"com.apple.developer.team-identifier":p["TeamIdentifier"][0],"get-task-allow":bool(allowed.get("get-task-allow",False))}
with open(target,"wb") as f:plistlib.dump(ent,f)
PY
    codesign --force --sign "$SCHEDULE_APPLE_IDENTITY" --entitlements "$out/entitlements.plist" "$app"
    codesign --verify --strict "$app"
    mkdir -p "$out/Payload";/usr/bin/ditto "$app" "$out/Payload/Schedule.app"
    (cd "$out" && /usr/bin/ditto -c -k --keepParent Payload Schedule.ipa)
elif [ "$platform" = iphoneos ] && [ -e "$app/embedded.mobileprovision" ]; then
    echo "Use a fresh build directory to create an unsigned build after signing." >&2;exit 1
fi
(cd "$out" && /usr/bin/ditto -c -k --sequesterRsrc --keepParent Schedule.app "Schedule-$platform-$mode.zip")
echo "$app"
