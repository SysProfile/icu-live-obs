#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 SysProfile
# Compila el plugin ICU.Live para OBS en Mac y en Linux.
#   Mac:   hace falta OBS en /Applications, las herramientas de Xcode, los encabezados de libobs (OBS_SRC, la carpeta
#          libobs del código de OBS) y los de simde (SIMDE). Resultado: build/icu-live.plugin
#   Linux: paquetes obs-studio, libobs-dev, g++, pkg-config, libcurl4-openssl-dev, libpango1.0-dev,
#          libgdk-pixbuf-2.0-dev y zlib1g-dev. Resultado: build/linux/icu-live
# Con --install lo copia a la carpeta de plugins del usuario.
set -e
cd "$(dirname "$0")"
VER=$(sed -n 's/^#define ICU_PLUGIN_VERSION "\(.*\)"/\1/p' src/icu-live-source.cpp)
SRC="src/icu-live-source.cpp src/gt-import.cpp src/posix.cpp"
FLAGS="-std=c++17 -O2 -fPIC -fvisibility=hidden -Wall -Wextra -Wno-unused-parameter"

if [ "$(uname)" = Darwin ]; then
	OBS_APP=${OBS_APP:-/Applications/OBS.app}
	OBS_SRC=${OBS_SRC:-$HOME/Dev/obs/deps/obs-studio-30.0.2/libobs}
	SIMDE=${SIMDE:-$HOME/Dev/obs/deps/simde}
	OUT=build/icu-live.plugin
	rm -rf "$OUT"
	mkdir -p "$OUT/Contents/MacOS" build/gen
	printf '#pragma once\n#define OBS_RELEASE_CANDIDATE 0\n#define OBS_BETA 0\n' > build/gen/obsconfig.h
	clang++ $FLAGS -bundle -arch arm64 -mmacosx-version-min=13.0 -isystem "$OBS_SRC" -isystem "$SIMDE" -Ibuild/gen \
		$SRC src/gfx-coretext.cpp -F "$OBS_APP/Contents/Frameworks" -framework libobs -framework CoreFoundation \
		-framework CoreGraphics -framework CoreText -framework ImageIO -framework Security -lcurl -lz \
		-o "$OUT/Contents/MacOS/icu-live"
	cat > "$OUT/Contents/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>CFBundleExecutable</key><string>icu-live</string>
<key>CFBundleIdentifier</key><string>live.icu.obs-plugin</string>
<key>CFBundleName</key><string>ICU.Live</string>
<key>CFBundlePackageType</key><string>BNDL</string>
<key>CFBundleShortVersionString</key><string>$VER</string>
<key>CFBundleVersion</key><string>$VER</string>
<key>LSMinimumSystemVersion</key><string>13.0</string>
</dict></plist>
PLIST
	cp -R data "$OUT/Contents/Resources"
	codesign --force --sign "${SIGN_ID:--}" "$OUT"
	DEST="$HOME/Library/Application Support/obs-studio/plugins"
else
	OUT=build/linux/icu-live
	rm -rf "$OUT"
	mkdir -p "$OUT/bin/64bit"
	PC=${PKG_CONFIG:-pkg-config}
	PKGS="libobs pangocairo pangoft2 fontconfig gdk-pixbuf-2.0 libcurl zlib"
	g++ $FLAGS -shared $SRC src/gfx-cairo.cpp $($PC --cflags $PKGS) $($PC --libs $PKGS) -pthread -o "$OUT/bin/64bit/icu-live.so"
	cp -R data "$OUT/data"
	DEST="${XDG_CONFIG_HOME:-$HOME/.config}/obs-studio/plugins"
fi
echo "Listo: $OUT ($VER)"
if [ "$1" = --install ]; then
	mkdir -p "$DEST"
	rm -rf "$DEST/$(basename "$OUT")"
	cp -R "$OUT" "$DEST/"
	echo "Instalado en $DEST"
fi
