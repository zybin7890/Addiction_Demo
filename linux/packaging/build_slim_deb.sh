#!/usr/bin/env bash
set -euo pipefail

WORK_DIR="${1:-/root/work-addiction}"
BUILD_DIR="${WORK_DIR}/build"
STAGE_DIR="${WORK_DIR}/slim-stage"
DEB_OUT="${WORK_DIR}/addiction-demo-4.22-slim_4.22.1-1_amd64.deb"

rm -rf "${STAGE_DIR}"
mkdir -p "${STAGE_DIR}/DEBIAN" \
         "${STAGE_DIR}/usr/bin" \
         "${STAGE_DIR}/usr/lib/addiction-demo-4.22/Addiction_Demo/Binaries/Win64" \
         "${STAGE_DIR}/usr/lib/addiction-demo-4.22/Addiction_Demo/Content/Paks" \
         "${STAGE_DIR}/usr/share/applications" \
         "${STAGE_DIR}/usr/share/pixmaps" \
         "${STAGE_DIR}/usr/share/addiction-demo-4.22/profiles/sdr/Saved/Config/WindowsNoEditor" \
         "${STAGE_DIR}/usr/share/addiction-demo-4.22/profiles/hdr/Saved/Config/WindowsNoEditor" \
         "${STAGE_DIR}/usr/share/doc/addiction-demo-4.22"

# Install and strip 64-bit C++26 ELFs
install -m 0755 "${BUILD_DIR}/addiction-demo-4.22" "${STAGE_DIR}/usr/bin/addiction-demo-4.22"
install -m 0755 "${BUILD_DIR}/addiction-demo-4.22-gui" "${STAGE_DIR}/usr/bin/addiction-demo-4.22-gui"
strip --strip-unneeded "${STAGE_DIR}/usr/bin/addiction-demo-4.22" "${STAGE_DIR}/usr/bin/addiction-demo-4.22-gui"

install -m 0644 "${WORK_DIR}/src/packaging/addiction-demo-4.22.desktop" \
        "${STAGE_DIR}/usr/share/applications/addiction-demo-4.22.desktop"
install -m 0644 "${WORK_DIR}/src/packaging/addiction-demo-4.22.png" \
        "${STAGE_DIR}/usr/share/pixmaps/addiction-demo-4.22.png"

cp -a "${WORK_DIR}/assets/profiles/sdr/WindowsNoEditor/." \
      "${STAGE_DIR}/usr/share/addiction-demo-4.22/profiles/sdr/Saved/Config/WindowsNoEditor/"
cp -a "${WORK_DIR}/assets/profiles/hdr/WindowsNoEditor/." \
      "${STAGE_DIR}/usr/share/addiction-demo-4.22/profiles/hdr/Saved/Config/WindowsNoEditor/"
install -m 0644 "${WORK_DIR}/assets/doc/README.md" "${STAGE_DIR}/usr/share/doc/addiction-demo-4.22/README.md"
install -m 0644 "${WORK_DIR}/assets/doc/LICENSE" "${STAGE_DIR}/usr/share/doc/addiction-demo-4.22/LICENSE"

# Tiny stub payload for slim VM verification
printf 'MZ_STUB_MAIN_422' > "${STAGE_DIR}/usr/lib/addiction-demo-4.22/Addiction_Demo.exe"
printf 'MZ_STUB_SHIP_422' > "${STAGE_DIR}/usr/lib/addiction-demo-4.22/Addiction_Demo/Binaries/Win64/Addiction_Demo-Win64-Shipping.exe"
printf 'UE4_STUB_PAK_422_SLIM_VERIFICATION' > "${STAGE_DIR}/usr/lib/addiction-demo-4.22/Addiction_Demo/Content/Paks/Addiction_Demo-WindowsNoEditor.pak"

find "${STAGE_DIR}/usr" -type d -exec chmod 0755 {} +
find "${STAGE_DIR}/usr" -type f ! -path "${STAGE_DIR}/usr/bin/*" -exec chmod 0644 {} +

# Compute shlibdeps using a temporary debian/control stub
TMP_SHLIB_DIR="$(mktemp -d)"
mkdir -p "${TMP_SHLIB_DIR}/debian"
cat > "${TMP_SHLIB_DIR}/debian/control" <<'EOF'
Source: addiction-demo-4.22
Section: games
Priority: optional
Maintainer: zybin7890 <zybin7890@users.noreply.github.com>

Package: addiction-demo-4.22
Architecture: amd64
Description: Addiction Demo 4.22.1 RTX
EOF
(cd "${TMP_SHLIB_DIR}" && dpkg-shlibdeps -O "${STAGE_DIR}/usr/bin/addiction-demo-4.22" "${STAGE_DIR}/usr/bin/addiction-demo-4.22-gui" > "${TMP_SHLIB_DIR}/deps.txt")
SHLIB_DEPS="$(sed -n 's/^shlibs:Depends=//p' "${TMP_SHLIB_DIR}/deps.txt")"
rm -rf "${TMP_SHLIB_DIR}"

INSTALLED_SIZE="$(du -sk "${STAGE_DIR}/usr" | awk '{print $1}')"

cat > "${STAGE_DIR}/DEBIAN/control" <<EOF
Package: addiction-demo-4.22
Version: 4.22.1-1
Section: games
Priority: optional
Architecture: amd64
Installed-Size: ${INSTALLED_SIZE}
Maintainer: zybin7890 <zybin7890@users.noreply.github.com>
Depends: ${SHLIB_DEPS}
Recommends: wine64 | umu-launcher, vulkan-tools
Description: Authentic UE 4.22.1 Addiction Fuka Real-Time Ray Tracing Demo (Slim VM Test)
 Native 64-bit C++26 Linux CLI and GTK3 launcher orchestrating the authentic
 UE 4.22.1 NVIDIA RTX Fix release via Proton/umu-run/Wine + VKD3D-Proton.
EOF

cat > "${STAGE_DIR}/DEBIAN/postinst" <<'EOF'
#!/bin/sh
set -e
if [ "$1" = "configure" ]; then
    if command -v update-desktop-database >/dev/null 2>&1; then
        update-desktop-database -q /usr/share/applications || true
    fi
    if command -v gtk-update-icon-cache >/dev/null 2>&1 && [ -d /usr/share/icons/hicolor ]; then
        gtk-update-icon-cache -q /usr/share/icons/hicolor || true
    fi
fi
exit 0
EOF
chmod 0755 "${STAGE_DIR}/DEBIAN/postinst"

cat > "${STAGE_DIR}/DEBIAN/prerm" <<'EOF'
#!/bin/sh
set -e
exit 0
EOF
chmod 0755 "${STAGE_DIR}/DEBIAN/prerm"

(cd "${STAGE_DIR}" && find usr -type f -print0 | LC_ALL=C sort -z | xargs -0 md5sum > DEBIAN/md5sums)
chmod 0644 "${STAGE_DIR}/DEBIAN/md5sums"
chmod 0644 "${STAGE_DIR}/DEBIAN/control"

dpkg-deb --root-owner-group -Zgzip --build "${STAGE_DIR}" "${DEB_OUT}"
echo "Built slim deb: ${DEB_OUT}"
echo "SHLIB_DEPS=${SHLIB_DEPS}"
