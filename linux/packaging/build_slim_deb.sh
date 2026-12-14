#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
LINUX_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"
REPO_ROOT="$(cd "${LINUX_DIR}/.." && pwd)"

if [[ $# -ge 1 && -d "${1}/src/packaging" ]]; then
    WORK_DIR="${1}"
    BUILD_DIR="${WORK_DIR}/build"
    STAGE_DIR="${WORK_DIR}/slim-stage"
    DEB_OUT="${WORK_DIR}/addiction-demo-4.22-slim_4.22.1-1_amd64.deb"
    PACKAGING_DIR="${WORK_DIR}/src/packaging"
    SDR_PROFILES_DIR="${WORK_DIR}/assets/profiles/sdr/WindowsNoEditor"
    HDR_PROFILES_DIR="${WORK_DIR}/assets/profiles/hdr/WindowsNoEditor"
    DOC_README="${WORK_DIR}/assets/doc/README.md"
    DOC_LICENSE="${WORK_DIR}/assets/doc/LICENSE"
else
    BUILD_DIR="${1:-${LINUX_DIR}/build}"
    STAGE_DIR="${BUILD_DIR}/slim-stage"
    DEB_OUT="${BUILD_DIR}/addiction-demo-4.22-slim_4.22.1-1_amd64.deb"
    PACKAGING_DIR="${LINUX_DIR}/packaging"
    SDR_PROFILES_DIR="${PACKAGING_DIR}/profiles/sdr"
    HDR_PROFILES_DIR="${PACKAGING_DIR}/profiles/hdr"
    DOC_README="${REPO_ROOT}/README.md"
    DOC_LICENSE="${REPO_ROOT}/LICENSE"
fi

if [[ ! -x "${BUILD_DIR}/addiction-demo-4.22" || ! -x "${BUILD_DIR}/addiction-demo-4.22-gui" ]]; then
    echo "Error: expected built Release binaries in ${BUILD_DIR}" >&2
    exit 1
fi

rm -rf "${STAGE_DIR}"
mkdir -p "${STAGE_DIR}/DEBIAN" \
         "${STAGE_DIR}/usr/bin" \
         "${STAGE_DIR}/usr/lib/addiction-demo-4.22" \
         "${STAGE_DIR}/usr/share/applications" \
         "${STAGE_DIR}/usr/share/pixmaps" \
         "${STAGE_DIR}/usr/share/addiction-demo-4.22/profiles/sdr/Saved/Config/WindowsNoEditor" \
         "${STAGE_DIR}/usr/share/addiction-demo-4.22/profiles/hdr/Saved/Config/WindowsNoEditor" \
         "${STAGE_DIR}/usr/share/doc/addiction-demo-4.22"

# Install and strip 64-bit C++26 ELFs
install -m 0755 "${BUILD_DIR}/addiction-demo-4.22" "${STAGE_DIR}/usr/bin/addiction-demo-4.22"
install -m 0755 "${BUILD_DIR}/addiction-demo-4.22-gui" "${STAGE_DIR}/usr/bin/addiction-demo-4.22-gui"
strip --strip-unneeded "${STAGE_DIR}/usr/bin/addiction-demo-4.22" "${STAGE_DIR}/usr/bin/addiction-demo-4.22-gui"

install -m 0644 "${PACKAGING_DIR}/addiction-demo-4.22.desktop" \
        "${STAGE_DIR}/usr/share/applications/addiction-demo-4.22.desktop"
install -m 0644 "${PACKAGING_DIR}/addiction-demo-4.22.png" \
        "${STAGE_DIR}/usr/share/pixmaps/addiction-demo-4.22.png"

cp -a "${SDR_PROFILES_DIR}/." \
      "${STAGE_DIR}/usr/share/addiction-demo-4.22/profiles/sdr/Saved/Config/WindowsNoEditor/"
cp -a "${HDR_PROFILES_DIR}/." \
      "${STAGE_DIR}/usr/share/addiction-demo-4.22/profiles/hdr/Saved/Config/WindowsNoEditor/"

if [[ -f "${PACKAGING_DIR}/copyright" ]]; then
    install -m 0644 "${PACKAGING_DIR}/copyright" "${STAGE_DIR}/usr/share/doc/addiction-demo-4.22/copyright"
else
    install -m 0644 "${DOC_LICENSE}" "${STAGE_DIR}/usr/share/doc/addiction-demo-4.22/copyright"
fi
install -m 0644 "${DOC_README}" "${STAGE_DIR}/usr/share/doc/addiction-demo-4.22/README.md"
install -m 0644 "${DOC_LICENSE}" "${STAGE_DIR}/usr/share/doc/addiction-demo-4.22/LICENSE"

# Slim package ships no game binaries or stubs; document user-space payload import in /usr/lib/addiction-demo-4.22
cat > "${STAGE_DIR}/usr/lib/addiction-demo-4.22/README.payload.txt" <<'EOF'
This slim Debian package provides the native Linux C++26 CLI and GTK3 launcher
for Addiction Demo (UE 4.22.1 RTX Fix) without bundled game binaries or assets.

Import your copy of the demo into ~/.local/share/addiction-demo-4.22/payload
(no root permissions required) using either:

  addiction-demo-4.22 --import-archives \
    Addiction_Demo_UE4.22_RTX_Fix_EXE_Runtime.7z \
    Addiction_Demo_UE4.22_Assets_PAK.7z

or:

  addiction-demo-4.22 --import-dir /path/to/Addiction_Demo_UE4.22_RTX_Fix

or open addiction-demo-4.22-gui and click "Import Folder..." / "Import .7z...".
EOF

chmod 0755 "${STAGE_DIR}"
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
Homepage: https://github.com/zybin7890/Addiction_Demo
Depends: ${SHLIB_DEPS}
Recommends: 7zip | p7zip-full, wine64 | umu-launcher, gamescope, vulkan-tools
Description: Authentic UE 4.22.1 Addiction Fuka Real-Time Ray Tracing Demo Launcher
 Native 64-bit C++26 Linux CLI and GTK3 launcher orchestrating the authentic
 UE 4.22.1 NVIDIA RTX Fix release via Proton/umu-run/Wine + VKD3D-Proton,
 with split .7z user-payload importer, JSON diagnostics, and Gamescope HDR.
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
rm -rf "${STAGE_DIR}"
echo "Built slim deb: ${DEB_OUT}"
echo "SHLIB_DEPS=${SHLIB_DEPS}"
