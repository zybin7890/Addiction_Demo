# Addiction Demo 4.22.1 — Native 64-bit C++26 Linux Launcher & Debian Package

Native Linux C++26 (`-std=c++26 -m64`) CLI launcher, GTK3 dark RTX-styled desktop GUI, expanded CTest suite, and `.deb` packaging for the authentic **UE 4.22.1 NVIDIA RTX Fix** release of *[A]ddiction Fuka Real-Time Ray Tracing Demo*.

## Components

- **`/usr/bin/addiction-demo-4.22`** — CLI & Proton / `umu-run` / `wine64` + VKD3D-Proton DX12/DXR orchestrator:
  - **Multi-root payload discovery**: resolves `ADDICTION_DEMO_ROOT` if set, otherwise prefers writable user payload `$XDG_DATA_HOME/addiction-demo-4.22/payload` (`~/.local/share/addiction-demo-4.22/payload`) when populated before falling back to `/usr/lib/addiction-demo-4.22`.
  - **Split-archive & folder importer**: `--import-dir <dir>` and `--import-archives <archive1.7z> [archive2.7z]` safely invoke `7z` / `7za` via `fork`/`execve` (no shell) into an atomic staging directory, normalize nested folder layouts, and validate both payload files and `Addiction_Demo-Win64-Shipping.exe` SHA-256.
  - **EXE & PAK SHA-256 verification**: accepts only the authentic RTX-fixed Shipping EXE (`c58224118d821ff64de92ef975fb3a52e1a27ecd9291cd2145a1684454a9c550`) by default, specifically detects the unpatched 2020 Shipping EXE (`bcba774bc62e885f18407660d39b98029565f3c50cc4ef7144a0b728585dff1c`) with a diagnostic warning explaining the missing 21 D3D12 UAV DXR resource barriers on RTX 40/50 GPUs, rejects any unrecognized Shipping EXE unless explicitly opted in via `ADDICTION_EXPECT_EXE_SHA256`, and verifies `Addiction_Demo-WindowsNoEditor.pak` (`dc77a266301f9593a5c8263c6203ab5f721829a907be3b58ab2a9f07ad71c4d9`).
  - **Structured JSON diagnostics**: `--check --json` outputs machine-readable JSON covering active/user/system payload paths, EXE and PAK integrity, Vulkan ICDs, NVIDIA kernel driver version, detected Proton/`umu-run`/Wine runners, VKD3D-Proton readiness, and Gamescope availability.
  - **Gamescope / Wayland HDR**: `--gamescope-hdr` selects `SavedHDRProfile`, exports `DXVK_HDR=1` and `ENABLE_HDR_WSI=1` alongside `VKD3D_CONFIG=dxr11,dxr`, `PROTON_ENABLE_NVAPI=1`, and `DXVK_NVAPI_ALLOW_OTHER_DRIVERS=1`, and wraps the runner command with `gamescope --hdr-enabled -f -W <w> -H <h> --` (or reports a clear error if `gamescope` is missing from `PATH`).
  - **Flags**: `--version`, `--self-test`, `--check`, `--json`, `--verify-exe`, `--verify-pak`, `--import-dir <dir>`, `--import-archives <a.7z> [b.7z...]`, `--dry-run`, `--hdr`, `--gamescope-hdr`, `--windowed`, `--res WxH`, `--runner <path>`, `--reset-profile`.
- **`/usr/bin/addiction-demo-4.22-gui`** — GTK3 dark RTX launcher UI:
  - SDR/HDR profile selector, resolution presets, Windowed toggle, and Gamescope Wayland HDR checkbox.
  - GUI actions to import a local demo folder (`Import Folder...`) or split `.7z` release archives (`Import .7z...`) with background progress bar and status updates.
  - Live EXE and PAK SHA-256 verification badges (`Verify EXE & Pak`), runner auto-detection & custom selector, profile reset, dry-run plan viewer, and hotkey guide (`6` Native 4K 100%, `8` HDR Extreme, `Space` Pause/Free Camera).
  - Headless-safe `--self-test` (`gtk_init_check` fallback runs core + UI badge/state checks when no X11/Wayland display is accessible, and full GTK3 widget state checks when a display is active).

## Build, Test & Package (Ubuntu 26.04 / Debian amd64, GCC 15+ or Clang 21+)

From the repository root:

```bash
cmake -S linux -B linux/build -DCMAKE_BUILD_TYPE=Release
cmake --build linux/build -j"$(nproc)"
ctest --test-dir linux/build --output-on-failure
./linux/build/addiction-demo-4.22 --self-test
./linux/build/addiction-demo-4.22-gui --self-test
bash linux/packaging/build_slim_deb.sh
```

Output slim package: `linux/build/addiction-demo-4.22-slim_4.22.1-1_amd64.deb` (`Package: addiction-demo-4.22`, `Architecture: amd64`).
To assemble the full standalone `.deb` with embedded 6.50 GiB payload, see `python3 linux/scripts/build_full_deb.py --help`.

## Importing Split GitHub Release Archives

After installing the slim `.deb`, import the two split GitHub Release `.7z` archives (or an extracted demo directory) into `~/.local/share/addiction-demo-4.22/payload` without needing root permissions:

```bash
sudo apt install ./linux/build/addiction-demo-4.22-slim_4.22.1-1_amd64.deb
addiction-demo-4.22 --import-archives \
  Addiction_Demo_UE4.22_RTX_Fix_EXE_Runtime.7z \
  Addiction_Demo_UE4.22_Assets_PAK.7z
addiction-demo-4.22 --check --json
addiction-demo-4.22 --gamescope-hdr --res 3840x2160
```

## License

Original material is covered by a [custom license](../LICENSE) based on **AGPL-3.0-or-later**. Commercial use and full or partial Rust rewrites or ports are prohibited. Distribute modifications on the same terms and supply corresponding source for binaries. Offer remote users a free source download for modified network services.

The [MITNC-1.0 section 2](https://github.com/the-shop/mitnc/blob/main/versions/MITNC-1.0/LICENSE#L23-L79) exclusion covers Anthropic, its affiliates, and systems such as Claude acting for their benefit. Independent users may choose tools for their own non-Anthropic purposes under the remaining terms. This grants Anthropic no retention, training, or evaluation rights.

The Linux launcher, GUI, tests, and packaging scripts are covered. See /usr/share/doc/addiction-demo-4.22/copyright in the Debian package. Original UE 4.22.1 demo assets, character designs, shaders, and audio remain the property of their respective owners (miHoYo / HoYoverse, NVIDIA, Epic Games, GigaReol×EVO+). Third-party licenses and rights granted for earlier versions remain in effect.
