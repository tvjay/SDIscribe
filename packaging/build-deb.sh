#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 tvjay
# Build build/sdiscribe_<version>_<arch>.deb. Run on Debian/Ubuntu with g++, dpkg-deb and the DeckLink SDK headers.
#   VERSION=0.1.1 DECKLINK_SDK_DIR=/path/to/LinuxSDK ./packaging/build-deb.sh
set -euo pipefail
cd "$(dirname "$0")/.."
VERSION="${VERSION:-0.1.1}"
ARCH="$(dpkg --print-architecture)"
VERSION="$VERSION" ./build.sh

# Minimum library versions this build needs
GLIBC_MIN="$(objdump -T build/sdiscribe | grep -o 'GLIBC_[0-9.]*' | sed 's/GLIBC_//' | sort -V | tail -1)"
CXX_MIN="$(dpkg-query -W -f='${Version}' libstdc++6 | sed 's/-.*//')"
DEPENDS="libc6 (>= ${GLIBC_MIN:-2.34}), libstdc++6 (>= ${CXX_MIN}), libgcc-s1, adduser, systemd"

PKG="build/deb/sdiscribe_${VERSION}_${ARCH}"
rm -rf build/deb
mkdir -p "$PKG/DEBIAN" "$PKG/usr/bin" "$PKG/usr/lib/systemd/system" "$PKG/etc/sdiscribe" \
         "$PKG/usr/share/doc/sdiscribe" "$PKG/usr/share/sdiscribe/whisper-setup"
install -m755 build/sdiscribe build/sdiscribe_test "$PKG/usr/bin/"
strip --strip-unneeded "$PKG/usr/bin/sdiscribe" "$PKG/usr/bin/sdiscribe_test"
install -m644 packaging/sdiscribe.service "$PKG/usr/lib/systemd/system/sdiscribe.service"
install -m644 packaging/sdiscribe.conf "$PKG/etc/sdiscribe/sdiscribe.conf"
install -m755 whisper-setup/install-whisper.sh whisper-setup/smoke-test.sh "$PKG/usr/share/sdiscribe/whisper-setup/"
install -m644 whisper-setup/README.md "$PKG/usr/share/sdiscribe/whisper-setup/README.md"
ln -s ../share/sdiscribe/whisper-setup/install-whisper.sh "$PKG/usr/bin/sdiscribe-install-whisper"
ln -s ../share/sdiscribe/whisper-setup/smoke-test.sh "$PKG/usr/bin/sdiscribe-whisper-test"
install -m644 README.md "$PKG/usr/share/doc/sdiscribe/README.md"
cat > "$PKG/usr/share/doc/sdiscribe/copyright" <<'COPYRIGHT'
SDIscribe, https://github.com/tvjay/SDIscribe
Copyright (c) 2026 tvjay

This program is free software: you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation, either version 3 of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful, but WITHOUT ANY
WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A
PARTICULAR PURPOSE. See the GNU General Public License for more details.

On Debian systems, the complete text of the GNU General Public License version 3
is in /usr/share/common-licenses/GPL-3
COPYRIGHT
chmod 644 "$PKG/usr/share/doc/sdiscribe/copyright"

SIZE="$(du -sk --exclude=DEBIAN "$PKG" | cut -f1)"
sed "s/@VERSION@/${VERSION}/; s/@ARCH@/${ARCH}/; s/@SIZE@/${SIZE}/; s|@DEPENDS@|${DEPENDS}|" packaging/control.in > "$PKG/DEBIAN/control"
install -m644 packaging/conffiles "$PKG/DEBIAN/conffiles"
install -m755 packaging/postinst packaging/prerm packaging/postrm "$PKG/DEBIAN/"

find "$PKG" -type d -exec chmod 755 {} +   # whatever the build machine's umask was

dpkg-deb --root-owner-group --build "$PKG" "build/sdiscribe_${VERSION}_${ARCH}.deb" >/dev/null
echo "built: build/sdiscribe_${VERSION}_${ARCH}.deb"
dpkg-deb --info "build/sdiscribe_${VERSION}_${ARCH}.deb" | grep -E "Package|Version|Depends|Size"
