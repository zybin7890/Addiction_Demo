# Addiction Demo 4.22.1 — Native 64-bit C++26 Linux Launcher & Debian Package

Native Linux C++26 (`-std=c++26 -m64`) CLI launcher, GTK3 dark RTX-styled desktop GUI, CTest suite, and standalone `.deb` packager for the authentic **UE 4.22.1 NVIDIA RTX Fix** release of *[A]ddiction Fuka Real-Time Ray Tracing Demo*.

## Components

- **`/usr/bin/addiction-demo-4.22`** — CLI & Proton / `umu-run` / `wine64` + VKD3D-Proton DX12/DXR orchestrator:
  - Validates the installed UE 4.22.1 payload under `/usr/lib/addiction-demo-4.22` (overridable via `ADDICTION_DEMO_ROOT`).
  - Probes Linux Vulkan ICDs (`/usr/share/vulkan/icd.d/*.json`), NVIDIA driver (`/proc/driver/nvidia/version`), and DX12/DXR runners (`umu-run`, Steam Proton, `wine64` + `vkd3d-proton`).
  - Seeds and isolates writable user profiles under `~/.local/share/addiction-demo-4.22/SavedProfile` (or `SavedHDRProfile` with `--hdr`) from `/usr/share/addiction-demo-4.22/profiles/{sdr,hdr}`, maps Linux paths to Wine `Z:\...`, and configures `VKD3D_CONFIG=dxr11,dxr`, `PROTON_ENABLE_NVAPI=1`, and `DXVK_NVAPI_ALLOW_OTHER_DRIVERS=1`.
  - Flags: `--version`, `--self-test`, `--check`, `--verify-pak`, `--dry-run`, `--hdr`, `--windowed`, `--res WxH`, `--runner <path>`, `--reset-profile`.
- **`/usr/bin/addiction-demo-4.22-gui`** — GTK3 dark RTX launcher UI with SDR/HDR selector, resolution presets, runner auto-detect & custom selector, integrity/probe status, profile reset, hotkey guide (`6` Native 4K 100%, `8` HDR Extreme, `Space` Pause/Free Camera), and `--self-test` / `--version`.

## Build & Test (Debian 13 / GCC 14+)

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
ctest --test-dir build --output-on-failure
xvfb-run -a ./build/addiction-demo-4.22-gui --self-test
```

## Debian Installation

```bash
sudo apt install ./addiction-demo-4.22_4.22.1-1_amd64.deb
```

## License

The Linux launcher, GUI, tests, and packaging scripts are licensed under the **MIT License** (`../LICENSE`). Original UE 4.22.1 demo assets, character designs, shaders, and audio remain the property of their respective owners (miHoYo / HoYoverse, NVIDIA, Epic Games, GigaReol×EVO+).
