#!/bin/zsh
# Builds build/reMic.app (with the driver inside). Needs only the Xcode Command Line Tools.
set -euo pipefail
cd "${0:A:h}"
MIN=14.4 ARCH=$(uname -m) APP=build/reMic.app
DRV=$APP/Contents/Resources/reMic.driver
rm -rf build && mkdir -p $APP/Contents/{MacOS,Resources} $DRV/Contents/MacOS

clang -O2 -Wall -bundle -fvisibility=hidden -mmacosx-version-min=$MIN driver/reMicDriver.c \
  -framework CoreAudio -framework CoreFoundation -o $DRV/Contents/MacOS/reMic & pids=($!)
clang -O2 -Wall -mmacosx-version-min=$MIN -c app/Mixer.c -o build/Mixer.o & pids+=($!)
swiftc tools/MakeIcon.swift -o build/makeicon & pids+=($!)
for p in $pids; do wait $p; done

swiftc -O -swift-version 5 -target $ARCH-apple-macos$MIN -parse-as-library -import-objc-header app/Mixer.h \
  app/*.swift build/Mixer.o -o $APP/Contents/MacOS/reMic
build/makeicon build/AppIcon.iconset
iconutil -c icns build/AppIcon.iconset -o $APP/Contents/Resources/AppIcon.icns
cp driver/Info.plist $DRV/Contents/; cp app/Info.plist $APP/Contents/

# Set SIGN_ID to a Developer ID to share the app; "-" signs for this Mac only.
codesign -f -s "${SIGN_ID:--}" $DRV
codesign -f -s "${SIGN_ID:--}" $APP
codesign --verify --deep --strict $APP
echo "Built $PWD/$APP"
