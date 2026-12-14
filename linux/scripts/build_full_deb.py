#!/usr/bin/env python3
"""Assemble the complete standalone 6.77 GB addiction-demo-4.22_4.22.1-1_amd64.deb on Windows."""

from __future__ import annotations

import argparse
from compression import zstd
import hashlib
import io
import math
import os
from pathlib import Path
import tarfile
import time


PACKAGE_NAME = "addiction-demo-4.22"
PACKAGE_VERSION = "4.22.1-1"

GAME_SRC = Path(r"E:\UE\Project\Addiction_Demo\Migration\RTXValidationGame")
SDR_PROFILE_SRC = Path(r"E:\UE\Project\Addiction_Demo\Migration\RTXValidationProfile\Saved\Config\WindowsNoEditor")
HDR_PROFILE_SRC = Path(r"E:\UE\Project\Addiction_Demo\Migration\RTXValidationHDRProfile\Saved\Config\WindowsNoEditor")
DOC_SRC = Path(r"E:\UE\Project\Addiction_Demo\Migration\GitHubReleaseStaging\extra_422")

POSTINST_SH = """#!/bin/sh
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
"""

PRERM_SH = """#!/bin/sh
set -e
exit 0
"""


class HashingReader:
    """File reader wrapper that computes MD5 while tarfile streams file bytes."""

    def __init__(self, path: Path) -> None:
        self._fp = path.open("rb")
        self.md5 = hashlib.md5()
        self.bytes_read = 0

    def read(self, size: int = -1) -> bytes:
        chunk = self._fp.read(size)
        if chunk:
            self.md5.update(chunk)
            self.bytes_read += len(chunk)
        return chunk

    def close(self) -> None:
        self._fp.close()

    def __enter__(self) -> "HashingReader":
        return self

    def __exit__(self, *args: object) -> None:
        self.close()


def make_dir_info(arc_path: str, mtime: int) -> tarfile.TarInfo:
    ti = tarfile.TarInfo(name=arc_path)
    ti.type = tarfile.DIRTYPE
    ti.mode = 0o755
    ti.uid = 0
    ti.gid = 0
    ti.uname = "root"
    ti.gname = "root"
    ti.mtime = mtime
    return ti


def add_bytes_to_tar(
    tf: tarfile.TarFile,
    arc_path: str,
    data: bytes,
    mode: int,
    mtime: int,
    md5sums: list[tuple[str, str]] | None = None,
) -> int:
    ti = tarfile.TarInfo(name=arc_path)
    ti.type = tarfile.REGTYPE
    ti.size = len(data)
    ti.mode = mode
    ti.uid = 0
    ti.gid = 0
    ti.uname = "root"
    ti.gname = "root"
    ti.mtime = mtime
    tf.addfile(ti, io.BytesIO(data))
    if md5sums is not None:
        digest = hashlib.md5(data).hexdigest()
        md5sums.append((arc_path.removeprefix("./"), digest))
    return len(data)


def add_file_to_tar(
    tf: tarfile.TarFile,
    src_path: Path,
    arc_path: str,
    mode: int,
    mtime: int,
    md5sums: list[tuple[str, str]],
) -> int:
    size = src_path.stat().st_size
    ti = tarfile.TarInfo(name=arc_path)
    ti.type = tarfile.REGTYPE
    ti.size = size
    ti.mode = mode
    ti.uid = 0
    ti.gid = 0
    ti.uname = "root"
    ti.gname = "root"
    ti.mtime = mtime
    with HashingReader(src_path) as hr:
        tf.addfile(ti, hr)
        assert hr.bytes_read == size, f"Short read on {src_path}: {hr.bytes_read} != {size}"
        md5sums.append((arc_path.removeprefix("./"), hr.md5.hexdigest()))
    return size


def ensure_parent_dirs(
    tf: tarfile.TarFile,
    arc_file_path: str,
    created_dirs: set[str],
    mtime: int,
) -> None:
    parts = arc_file_path.split("/")
    # parts[0] is '.', parts[-1] is filename
    cur = "."
    if cur not in created_dirs:
        tf.addfile(make_dir_info("./", mtime))
        created_dirs.add(cur)
    for part in parts[1:-1]:
        cur = f"{cur}/{part}"
        if cur not in created_dirs:
            tf.addfile(make_dir_info(cur + "/", mtime))
            created_dirs.add(cur)


def ar_header(name: str, size: int, mtime: int, mode: int = 0o100644) -> bytes:
    hdr = (
        f"{name:<16}"
        f"{mtime:<12}"
        f"{0:<6}"
        f"{0:<6}"
        f"{mode:<8o}"
        f"{size:<10}"
        "`\n"
    ).encode("ascii")
    assert len(hdr) == 60, f"Bad ar header length {len(hdr)}"
    return hdr


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--stage-dir", type=Path, required=True)
    parser.add_argument("--project-dir", type=Path, required=True)
    parser.add_argument("--out-deb", type=Path, required=True)
    parser.add_argument("--depends", type=str, required=True)
    parser.add_argument("--zstd-level", type=int, default=1)
    args = parser.parse_args()

    cli_bin = args.stage_dir / "bin" / "addiction-demo-4.22"
    gui_bin = args.stage_dir / "bin" / "addiction-demo-4.22-gui"
    desktop_file = args.project_dir / "packaging" / "addiction-demo-4.22.desktop"
    icon_file = args.project_dir / "packaging" / "addiction-demo-4.22.png"
    copyright_file = args.project_dir / "packaging" / "copyright"

    for p in [cli_bin, gui_bin, desktop_file, icon_file, GAME_SRC, SDR_PROFILE_SRC, HDR_PROFILE_SRC, DOC_SRC]:
        if not p.exists():
            raise FileNotFoundError(f"Missing required input: {p}")

    # Verify authentic 4.22.1 files are present
    pak_path = GAME_SRC / "Addiction_Demo" / "Content" / "Paks" / "Addiction_Demo-WindowsNoEditor.pak"
    if not pak_path.is_file() or pak_path.stat().st_size != 6977824465:
        raise RuntimeError(f"Authentic UE 4.22.1 pak check failed: {pak_path}")

    mtime = int(time.time())
    args.stage_dir.mkdir(parents=True, exist_ok=True)
    args.out_deb.parent.mkdir(parents=True, exist_ok=True)

    # Collect ordered list of (arc_path, src_path, mode)
    entries: list[tuple[str, Path, int]] = [
        ("./usr/bin/addiction-demo-4.22", cli_bin, 0o755),
        ("./usr/bin/addiction-demo-4.22-gui", gui_bin, 0o755),
        ("./usr/share/applications/addiction-demo-4.22.desktop", desktop_file, 0o644),
        ("./usr/share/pixmaps/addiction-demo-4.22.png", icon_file, 0o644),
        ("./usr/share/doc/addiction-demo-4.22/copyright", copyright_file if copyright_file.exists() else (DOC_SRC / "LICENSE"), 0o644),
        ("./usr/share/doc/addiction-demo-4.22/LICENSE", DOC_SRC / "LICENSE", 0o644),
        ("./usr/share/doc/addiction-demo-4.22/README.md", DOC_SRC / "README.md", 0o644),
    ]

    for fn in sorted(os.listdir(SDR_PROFILE_SRC)):
        p = SDR_PROFILE_SRC / fn
        if p.is_file():
            entries.append((f"./usr/share/addiction-demo-4.22/profiles/sdr/Saved/Config/WindowsNoEditor/{fn}", p, 0o644))

    for fn in sorted(os.listdir(HDR_PROFILE_SRC)):
        p = HDR_PROFILE_SRC / fn
        if p.is_file():
            entries.append((f"./usr/share/addiction-demo-4.22/profiles/hdr/Saved/Config/WindowsNoEditor/{fn}", p, 0o644))

    game_files: list[Path] = []
    for root, _, files in os.walk(GAME_SRC):
        for fn in files:
            game_files.append(Path(root) / fn)
    for p in sorted(game_files):
        rel = p.relative_to(GAME_SRC).as_posix()
        entries.append((f"./usr/lib/addiction-demo-4.22/{rel}", p, 0o644))

    entries.sort(key=lambda x: x[0])

    data_zst_path = args.stage_dir / "data.tar.zst"
    control_gz_path = args.stage_dir / "control.tar.gz"
    md5sums: list[tuple[str, str]] = []
    installed_kib = 0
    created_dirs: set[str] = set()

    t0 = time.monotonic()
    print(f"Streaming {len(entries)} files into {data_zst_path} (zstd level={args.zstd_level})...", flush=True)
    with zstd.open(data_zst_path, mode="wb", level=args.zstd_level) as zf:
        with tarfile.open(fileobj=zf, mode="w|", format=tarfile.GNU_FORMAT) as tf:
            for idx, (arc_path, src_path, mode) in enumerate(entries, 1):
                ensure_parent_dirs(tf, arc_path, created_dirs, mtime)
                fsize = add_file_to_tar(tf, src_path, arc_path, mode, mtime, md5sums)
                installed_kib += math.ceil(fsize / 1024) if fsize > 0 else 1
                if fsize > 50_000_000 or idx == len(entries):
                    elapsed = time.monotonic() - t0
                    print(f"  [{idx}/{len(entries)}] packed {arc_path} ({fsize:,} bytes) at {elapsed:.1f}s", flush=True)

    installed_kib += len(created_dirs) * 4

    control_txt = (
        f"Package: {PACKAGE_NAME}\n"
        f"Version: {PACKAGE_VERSION}\n"
        "Section: games\n"
        "Priority: optional\n"
        "Architecture: amd64\n"
        f"Installed-Size: {installed_kib}\n"
        "Maintainer: zybin7890 <zybin7890@users.noreply.github.com>\n"
        f"Depends: {args.depends}\n"
        "Recommends: wine64 | umu-launcher, vulkan-tools\n"
        "Description: Authentic UE 4.22.1 Addiction Fuka Real-Time Ray Tracing Demo\n"
        " Native 64-bit C++26 Linux CLI and GTK3 launcher orchestrating the authentic\n"
        " UE 4.22.1 NVIDIA RTX Fix release (miHoYo / NVIDIA GeForce 2020 showcase)\n"
        " via Proton/umu-run/Wine + VKD3D-Proton DX12/DXR.\n"
    )

    md5sums.sort(key=lambda x: x[0])
    md5sums_txt = "".join(f"{digest}  {rel}\n" for rel, digest in md5sums)

    with tarfile.open(control_gz_path, mode="w:gz", format=tarfile.GNU_FORMAT) as ctf:
        ctf.addfile(make_dir_info("./", mtime))
        add_bytes_to_tar(ctf, "./control", control_txt.encode("utf-8"), 0o644, mtime)
        add_bytes_to_tar(ctf, "./md5sums", md5sums_txt.encode("utf-8"), 0o644, mtime)
        add_bytes_to_tar(ctf, "./postinst", POSTINST_SH.encode("utf-8"), 0o755, mtime)
        add_bytes_to_tar(ctf, "./prerm", PRERM_SH.encode("utf-8"), 0o755, mtime)

    debian_binary = b"2.0\n"
    control_bytes = control_gz_path.read_bytes()
    data_zst_size = data_zst_path.stat().st_size

    tmp_deb = args.out_deb.with_suffix(".deb.tmp")
    print(f"Assembling Debian 2.0 archive {args.out_deb} (data.tar.zst={data_zst_size:,} bytes)...", flush=True)
    with tmp_deb.open("wb") as out:
        out.write(b"!<arch>\n")

        out.write(ar_header("debian-binary", len(debian_binary), mtime))
        out.write(debian_binary)
        if len(debian_binary) % 2 == 1:
            out.write(b"\n")

        out.write(ar_header("control.tar.gz", len(control_bytes), mtime))
        out.write(control_bytes)
        if len(control_bytes) % 2 == 1:
            out.write(b"\n")

        out.write(ar_header("data.tar.zst", data_zst_size, mtime))
        with data_zst_path.open("rb") as df:
            while True:
                buf = df.read(16 * 1024 * 1024)
                if not buf:
                    break
                out.write(buf)
        if data_zst_size % 2 == 1:
            out.write(b"\n")

    os.replace(tmp_deb, args.out_deb)
    total_time = time.monotonic() - t0
    final_size = args.out_deb.stat().st_size
    print(f"Done in {total_time:.1f}s -> {args.out_deb} ({final_size:,} bytes)", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
