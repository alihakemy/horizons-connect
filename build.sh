#!/bin/bash
# Builds dist/Horizons Connect.app and dist/HorizonsConnect-Windows. Needs Xcode tools and `brew install mingw-w64`.
set -euo pipefail
cd "$(dirname "$0")"; O=build; X=x86_64-w64-mingw32; mkdir -p $O dist; A="dist/Horizons Connect.app"; [ -n "${RELEASE:-}" ] && A="build/Horizons Connect.app"
WF="-std=c++20 -O2 -municode -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -DNOMINMAX -DWIN32_LEAN_AND_MEAN -Wall -Wno-unknown-pragmas -Wno-missing-braces -Wno-misleading-indentation"
MF="-std=c++17 -fobjc-arc -O2 -mmacosx-version-min=13.0 -Wall -Wno-missing-braces -Wno-deprecated-declarations"
swift assets/icon.swift $O && iconutil -c icns $O/AppIcon.iconset -o $O/AppIcon.icns && cp $O/app.ico assets/app.ico
pids=()
(cd win && $X-windres app.rc -O coff -o ../$O/app.o) & pids+=($!)
for f in win/main win/video win/audio win/internet win/clipboard core/node core/clip; do $X-g++ $WF -c $f.cpp -o $O/$(basename $f).obj & pids+=($!); done
for a in arm64 x86_64; do clang++ $MF -arch $a mac/*.mm core/node.cpp core/clip.cpp -o $O/DeskLink-$a -framework Cocoa -framework AVFoundation -framework VideoToolbox -framework CoreMedia -framework CoreVideo -framework ScreenCaptureKit -framework AudioToolbox -framework IOKit -framework ServiceManagement -framework SystemConfiguration -framework QuartzCore -framework Carbon -framework ApplicationServices -Wl,-sectcreate,__CGPreLoginApp,__cgpreloginapp,/dev/null & pids+=($!); done
for p in "${pids[@]}"; do wait $p; done
$X-g++ -municode -mwindows -static -s $O/*.obj $O/app.o -o $O/HorizonsConnect.exe -lws2_32 -liphlpapi -lbcrypt -ld3d11 -ldxgi -lmfplat -lmf -lmfuuid -lwmcodecdspuuid -lstrmiids -lole32 -lwindowscodecs -loleaut32 -luuid -lwinmm -lgdi32 -lshell32 -ladvapi32
mkdir -p "$A/Contents/MacOS" "$A/Contents/Resources"
rm -f "$A/Contents/MacOS/HorizonsConnect" # never overwrite a running program in place: macOS kills it
lipo -create $O/DeskLink-arm64 $O/DeskLink-x86_64 -output "$A/Contents/MacOS/HorizonsConnect"
cp mac/Info.plist "$A/Contents/"; cp $O/HorizonsConnect.exe "$A/Contents/Resources/"; cp $O/AppIcon.icns LICENSE "$A/Contents/Resources/"
# A real identity keeps the macOS permissions across rebuilds; ad-hoc is the fallback.
ID=$(security find-identity -v -p codesigning | awk '/Apple Development|Developer ID Application/{print $2; exit}')
[ -n "${RELEASE:-}" ] && ID=- # public builds: a personal certificate would publish its owner's email address
codesign --force --timestamp=none -s "${ID:--}" "$A"
if [ -n "${RELEASE:-}" ]; then # downloads for GitHub, without any pairing key
  R=release; mkdir -p $R; rm -f $R/*; cp $O/HorizonsConnect.exe $R/; cp LICENSE $R/LICENSE.txt; ditto -c -k --norsrc --noextattr --keepParent "$A" $R/HorizonsConnect-mac.zip
  (cd $R && shasum -a 256 * > SHA256.txt); echo "Built $R"; exit 0
fi
"$A/Contents/MacOS/HorizonsConnect" --export "$PWD/dist"
echo "Built $A and dist/HorizonsConnect-Windows"
