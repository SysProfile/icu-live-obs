#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 SysProfile
# Arma los paquetes del plugin para Linux (x86_64) en build/paquetes, a partir de una sola compilación:
#   .deb         Debian, Ubuntu y derivados
#   .rpm         Fedora y openSUSE
#   .pkg.tar.zst Arch y derivados
# Además de lo que pide build.sh, hacen falta dpkg-deb, rpmbuild (paquete rpm), bsdtar (libarchive-tools) y zstd.
set -e
cd "$(dirname "$0")"
VER=$(sed -n 's/^#define ICU_PLUGIN_VERSION "\(.*\)"/\1/p' src/icu-live-source.cpp)
NAME=obs-icu-live
WHO="SysProfile <897014+SysProfile@users.noreply.github.com>"
URL=https://icu.live
DESC="Datos y chat en vivo de ICU.Live como fuente de OBS Studio"
bash build.sh
B=build/linux/icu-live
OUT=$PWD/build/paquetes
W=$(mktemp -d) # en el disco de Linux: en una carpeta de Windows no se guardan los permisos
trap 'rm -rf "$W"' EXIT
mkdir -p "$OUT"
umask 022
strip --strip-unneeded "$B/bin/64bit/icu-live.so"

# tree <raíz> <carpeta de plugins>: los archivos como van instalados
tree() {
	install -Dm755 "$B/bin/64bit/icu-live.so" "$1$2/icu-live.so"
	mkdir -p "$1/usr/share/obs/obs-plugins/icu-live"
	cp -R data/. "$1/usr/share/obs/obs-plugins/icu-live/"
	install -Dm644 LICENSE "$1/usr/share/licenses/$NAME/LICENSE"
	find "$1/usr" -type d -exec chmod 755 {} +
	find "$1/usr/share" -type f -exec chmod 644 {} +
}

# --- .deb ---
D=$W/deb
tree "$D" /usr/lib/x86_64-linux-gnu/obs-plugins
mkdir -p "$D/DEBIAN" "$D/usr/share/doc/$NAME"
mv "$D/usr/share/licenses/$NAME/LICENSE" "$D/usr/share/doc/$NAME/copyright"
rm -rf "$D/usr/share/licenses"
cat > "$D/DEBIAN/control" <<CTL
Package: $NAME
Version: $VER
Architecture: amd64
Maintainer: $WHO
Installed-Size: $(du -sk "$D/usr" | cut -f1)
Depends: obs-studio (>= 30), libc6 (>= 2.34), libstdc++6 (>= 11), libcurl4t64 | libcurl4, libpangocairo-1.0-0, libpangoft2-1.0-0, libcairo2, libfontconfig1, libgdk-pixbuf-2.0-0, zlib1g
Recommends: fonts-noto-color-emoji
Section: video
Priority: optional
Homepage: $URL
Description: $DESC
 Agrega a OBS Studio la fuente ICU.Live, con espectadores, chat, encuestas y
 ranking del canal en tiempo real. Necesita una clave de ICU.Live.
CTL
dpkg-deb --root-owner-group -Zxz --build "$D" "$OUT/${NAME}_${VER}_amd64.deb" >/dev/null

# --- .rpm ---
# Las dependencias van a mano: las automáticas pedirían la versión de libcurl de Debian, que las demás no tienen, y libobs, que
# Fedora y openSUSE no declaran por separado (viene con obs-studio).
R=$W/rpm
tree "$R/files" /usr/lib64/obs-plugins
cat > "$W/$NAME.spec" <<SPEC
Name: $NAME
Version: $VER
Release: 1
Summary: $DESC
License: GPL-2.0-or-later
URL: $URL
Packager: $WHO
AutoReqProv: no
Requires: obs-studio >= 30
Requires: libc.so.6(GLIBC_2.34)(64bit)
Requires: libstdc++.so.6()(64bit)
Requires: libcurl.so.4()(64bit)
Requires: libpangocairo-1.0.so.0()(64bit)
Requires: libpangoft2-1.0.so.0()(64bit)
Requires: libcairo.so.2()(64bit)
Requires: libfontconfig.so.1()(64bit)
Requires: libgdk_pixbuf-2.0.so.0()(64bit)
Requires: libz.so.1()(64bit)
%description
Agrega a OBS Studio la fuente ICU.Live, con espectadores, chat, encuestas y
ranking del canal en tiempo real. Necesita una clave de ICU.Live.
%install
mkdir -p %{buildroot}
cp -a $R/files/. %{buildroot}/
%files
%defattr(-,root,root,-)
/usr/lib64/obs-plugins/icu-live.so
/usr/share/obs/obs-plugins/icu-live
/usr/share/licenses/$NAME
SPEC
rpmbuild -bb --quiet --target x86_64 --define "_topdir $R/top" --define "_rpmdir $OUT" \
	--define "_rpmfilename $NAME-$VER-1.x86_64.rpm" --define "_build_id_links none" --define "__os_install_post %{nil}" \
	--define "debug_package %{nil}" --define "_binary_payload w19.zstdio" "$W/$NAME.spec"

# --- Arch ---
A=$W/arch
tree "$A" /usr/lib/obs-plugins
cat > "$A/.PKGINFO" <<INFO
pkgname = $NAME
pkgbase = $NAME
pkgver = $VER-1
pkgdesc = $DESC
url = $URL
builddate = $(date +%s)
packager = $WHO
size = $(du -sb "$A/usr" | cut -f1)
arch = x86_64
license = GPL-2.0-or-later
depend = obs-studio>=30
depend = curl
depend = pango
depend = cairo
depend = fontconfig
depend = gdk-pixbuf2
depend = zlib
optdepend = noto-fonts-emoji: emojis del chat
INFO
(
	cd "$A"
	bsdtar -czf .MTREE --format=mtree --options='!all,use-set,type,uid,gid,mode,time,size,md5,sha256,link' \
		--uid 0 --gid 0 .PKGINFO usr
	bsdtar -cf - --uid 0 --gid 0 --uname root --gname root .PKGINFO .MTREE usr | zstd -q -19 -f -o "$OUT/$NAME-$VER-1-x86_64.pkg.tar.zst"
)
ls -l "$OUT"
