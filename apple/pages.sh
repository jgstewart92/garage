#!/bin/sh
# A step of the Xcode build: the pages (../web, the guide) go into the app as web/. GARAGE_TEST builds also get testflow.js.
set -eu
out="$TARGET_BUILD_DIR/$UNLOCALIZED_RESOURCES_FOLDER_PATH"
rm -rf "$out/web" "$out/testflow.js"
mkdir -p "$out"
python3 -B "$SRCROOT/../web/build-web.py" "$out/web"
case " ${GCC_PREPROCESSOR_DEFINITIONS:-} " in
    *" GARAGE_TEST"*) cp "$SRCROOT/testflow.js" "$out/testflow.js" ;;
esac
