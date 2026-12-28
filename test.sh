#!/bin/zsh
# Run after build.sh.
set -e; cd "${0:A:h}"
clang -O2 -Wall tests/test.c app/Mixer.c -framework CoreAudio -framework CoreFoundation -o build/test
build/test build/reMic.app/Contents/Resources/reMic.driver/Contents/MacOS/reMic
