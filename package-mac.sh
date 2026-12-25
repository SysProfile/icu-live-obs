#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 SysProfile
# Arma el instalador del plugin para Mac (build/ICU.Live-OBS-<versión>.pkg): compila, firma, lo valida Apple (notarización)
# y le pega el resultado. Va a la carpeta de plugins del usuario, sin pedir la contraseña de administrador.
# Datos de la firma, por variables: APP_ID y PKG_ID (los certificados «Developer ID»), KEYCHAIN y KEYCHAIN_PASS (archivo con
# la contraseña), y NOTARY_KEY, NOTARY_KEY_ID y NOTARY_ISSUER (clave de App Store Connect).
set -e
cd "$(dirname "$0")"
: "${APP_ID:?}" "${PKG_ID:?}" "${KEYCHAIN:?}" "${KEYCHAIN_PASS:?}" "${NOTARY_KEY:?}" "${NOTARY_KEY_ID:?}" "${NOTARY_ISSUER:?}"
VER=$(sed -n 's/^#define ICU_PLUGIN_VERSION "\(.*\)"/\1/p' src/icu-live-source.cpp)
security unlock-keychain -p "$(cat "$KEYCHAIN_PASS")" "$KEYCHAIN"
bash build.sh
W=build/pkg
rm -rf "$W"
mkdir -p "$W/root" "$W/res"
cp -R build/icu-live.plugin "$W/root/"
xattr -cr "$W/root"
codesign --force --options runtime --timestamp --keychain "$KEYCHAIN" --sign "$APP_ID" "$W/root/icu-live.plugin"
codesign --verify --strict "$W/root/icu-live.plugin"
# Que siempre vaya a la carpeta de OBS, aunque haya otra copia en el disco
pkgbuild --analyze --root "$W/root" "$W/parts.plist" >/dev/null
plutil -replace 0.BundleIsRelocatable -bool NO "$W/parts.plist"
# Reemplaza siempre lo que haya, aunque sea una versión más nueva
plutil -replace 0.BundleIsVersionChecked -bool NO "$W/parts.plist"
pkgbuild --root "$W/root" --component-plist "$W/parts.plist" --identifier live.icu.obs-plugin.pkg --version "$VER" \
	--install-location "/Library/Application Support/obs-studio/plugins" "$W/icu-live.pkg" >/dev/null
cat > "$W/res/fin.html" <<HTML
<html><head><meta charset="utf-8"></head><body style="font-family:-apple-system;font-size:13px">
<p><b>ICU.Live para OBS quedó instalado.</b></p>
<p>Si OBS está abierto, cerralo y volvé a abrirlo. En <b>Fuentes</b>, tocá «+», elegí <b>ICU.Live</b> y pegá la clave de tu
canal en «Clave nueva». La clave se genera en icu.live, en Integración.</p></body></html>
HTML
cat > "$W/dist.xml" <<XML
<?xml version="1.0" encoding="utf-8"?>
<installer-gui-script minSpecVersion="2">
<title>ICU.Live para OBS $VER</title>
<conclusion file="fin.html" mime-type="text/html"/>
<options customize="never" require-scripts="false" hostArchitectures="arm64"/>
<domains enable_anywhere="false" enable_currentUserHome="true" enable_localSystem="false"/>
<volume-check><allowed-os-versions><os-version min="13.0"/></allowed-os-versions></volume-check>
<choices-outline><line choice="plugin"/></choices-outline>
<choice id="plugin" title="Plugin"><pkg-ref id="live.icu.obs-plugin.pkg"/></choice>
<pkg-ref id="live.icu.obs-plugin.pkg" version="$VER">icu-live.pkg</pkg-ref>
</installer-gui-script>
XML
OUT="build/ICU.Live-OBS-$VER.pkg"
productbuild --distribution "$W/dist.xml" --resources "$W/res" --package-path "$W" "$W/all.pkg" >/dev/null
# Se rearma sin el nombre de usuario de quien lo compila
mkdir "$W/x"
(cd "$W/x" && xar -xf ../all.pkg && xar -cf ../clean.pkg --compression none --prop-exclude user --prop-exclude uid \
	--prop-exclude group --prop-exclude gid ./*)
productsign --timestamp --keychain "$KEYCHAIN" --sign "$PKG_ID" "$W/clean.pkg" "$OUT" >/dev/null
xcrun notarytool submit "$OUT" --key "$NOTARY_KEY" --key-id "$NOTARY_KEY_ID" --issuer "$NOTARY_ISSUER" --wait --timeout 20m
xcrun stapler staple "$OUT"
spctl -a -vv -t install "$OUT"
