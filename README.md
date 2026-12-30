# [A]ddiction_Demo

> 《Addiction Fuka 实时光线追踪 Demo》（2020）现代 RTX 显卡兼容性修复归档（UE 4.22.1 原汁原味修复版）。  
> *(注：受 GitHub URL 字符规则限制，仓库路径为 `zybin7890/Addiction_Demo`，标题与 Release 保留原作标准命名 `[A]ddiction_Demo`。)*

---

## 一、原作信息与致谢（Original Credits）

本项目的所有修复补丁与启动脚本仅用于技术研究、历史归档与现代 GPU 兼容性延续。**原始 Demo 美术资产、角色模型、动画、音乐与着色器版权均归原作者与版权方所有：**

- **原始技术演示**：《米哈游 Addiction Fuka 实时光线追踪 Demo》（2020 年 6 月 11 日伴随 GTC China / GeForce 演示发布）
  - **原作研发**：**米哈游（miHoYo / HoYoverse）**
  - **技术联合展示**：**英伟达 NVIDIA GeForce**
  - **官方公开来源**：
    - Bilibili 官方 4K 演示视频：[BV1bQ4y1P7Zy — 米哈游 Addiction Fuka 实时光线追踪 Demo 演示 - 4K](https://www.bilibili.com/video/BV1bQ4y1P7Zy/)
    - Bilibili 官方下载与使用指南：[cv5014973](https://www.bilibili.com/read/cv5014973)
- **角色与作品归属**：**符华（Fu Hua，影骑士·月轮）** — 《崩坏3》（*Honkai Impact 3rd*）© **miHoYo / HoYoverse**
- **使用曲目**：**《[A]ddiction》** — **GigaReol×EVO+**（作曲/编曲：**Giga**，作词：**Reol**，演唱：**EVO+**）
- **底层引擎与定制模块**：基于定制版 Unreal Engine 4.22.1（含 `PXRayTracing`、`PXDynamicBone`、`PXPendulumBone`、`IntensityForTone` 等定制管线）

---

## 二、为什么需要这个修复？（现代显卡问题根因）

2020 年原版可执行程序在当代 NVIDIA RTX 40 / 50 系显卡（如 RTX 5070 Ti Laptop + 新版 D3D12 驱动）直接运行时，会出现三类严重画面损坏：
1. **角色脸部大面积黑块**：DXR 环境遮蔽（`OcclusionMask` / `HitDistance`）在只读状态被当作 UAV 写入，产生 `NaN` 并经时域滤波污染肤色；
2. **蓝色舞台大面积白爆**：DXR 间接光照（2 张 `GlobalIlluminationTexture`）缺少 UAV 状态切换屏障，导致叠加后像素线性值异常冲高至 `(13648, 13576, 13248)` 并触发泛光过曝；
3. **橙色舞台地板频繁闪白**：6 张光追阴影输出纹理（`RWOcclusionMaskUAV`）、`PXReflection`（5 张）与 `PXTranslucency`（6 张）跨 Pass 读写缺少屏障。

---

## 三、`Addiction_Demo_UE4.22_RTX_Fix` 改动说明

本发布包**完整保留 2020 年原版全部效果、物理与资产**，唯一改动位于底层 D3D12 资源屏障：

- **精确改动内容**：
  - 仅在 `Addiction_Demo-Win64-Shipping.exe` 中补齐每帧 **12 次 `DispatchRays` 光追调度** 遗漏的 **21 项 UAV 纹理双向状态转换（`0xC0 -> 0x8 (UAV) -> 0xC0`）**：
    - DXR AO：`OcclusionMask` / `HitDistance`
    - DXR GI：2 张 `GlobalIlluminationTexture`
    - DXR Shadows：6 张 `RWOcclusionMaskUAV`
    - `PXReflection`：5 张反射输出
    - `PXTranslucency`：6 张半透明输出
  - 启动封装通过 `Launch_Addiction_Demo_4.22_RTX.bat` 传入 `-dx12 -UserDir=...` 使用独立配置目录，避免污染本机系统目录配置。
- **未改动的原版内容（100% 保持原貌）**：
  - 主资源包 `Addiction_Demo-WindowsNoEditor.pak` **未做任何字节修改**（SHA-256 与 2020 原版逐位一致：`dc77a266301f9593a5c8263c6203ab5f721829a907be3b58ab2a9f07ad71c4d9`）。
  - 原始 `8,266` 个着色器、原始 DXIL 光追字节码、角色卡通渲染（`IntensityForTone`）、`PXDynamicBone` / `PXPendulumBone` 物理摇曳、143 机位运镜、音效与粒子触发逻辑 **全部原版直出**，无人工压暗或特效削减。
- **文件指纹核验**：
  - 原 2020 `Addiction_Demo-Win64-Shipping.exe` SHA-256：`bcba774bc62e885f18407660d39b98029565f3c50cc4ef7144a0b728585dff1c`
  - 本版修复后 `Addiction_Demo-Win64-Shipping.exe` SHA-256：`c58224118d821ff64de92ef975fb3a52e1a27ecd9291cd2145a1684454a9c550`
  - 主包 `Addiction_Demo-WindowsNoEditor.pak` SHA-256：`dc77a266301f9593a5c8263c6203ab5f721829a907be3b58ab2a9f07ad71c4d9`
- **4K & HDR Extreme 使用指南**：
  - 双击 `Launch_Addiction_Demo_4.22_RTX.bat` 启动（默认 70% 渲染比例 + TAAU + SDR）。
  - **开启原生 4K（100% / 3840×2160）**：进入演出后按键盘数字键 **`6`**。
  - **开启 HDR Extreme（原生 10-bit ST.2084 PQ BT.2020）**：先在 Windows 显示设置开启系统 HDR 并保持全屏，进入后按数字键 **`8`** 切换内置 `BP_HDRControll`。
  - **暂停与自由镜头**：`Space` 键暂停、鼠标环视与自由机位漫游（与原版一致）。

---

## 四、分包下载与极限压缩解压说明（EXE/运行库 与 素材包分开上传）

为方便已有原版资源的用户快速更新，Release 采用 **Bandizip 极限 7z 压缩（`-fmt:7z -l:9`）**，并将 **程序/运行库** 与 **原版 `.pak` 素材包** 分开上传（单包均小于 `2 GiB`，无需分卷）：

1. **程序与启动包** `Addiction_Demo_UE4.22_RTX_Fix_EXE_Runtime.7z`（`50.68 MB`）：
   - 包含修复后的 `Addiction_Demo-Win64-Shipping.exe`、`Addiction_Demo.exe`、`Engine\` 运行库、`Launch_Addiction_Demo_4.22_RTX.bat`、`README.md`、`LICENSE`。
   - *若你本机已有原版 2020 Demo，只需下载这一个修复包，覆盖解压到原目录或把原版 `Addiction_Demo-WindowsNoEditor.pak` 放入 `Addiction_Demo\Content\Paks\` 即可！*
2. **原版素材包** `Addiction_Demo_UE4.22_Assets_PAK.7z`（`1295.16 MB`，由 `6.50 GiB` 原包极限压缩为单文件）：
   - 包含原版未修改的 `Addiction_Demo\Content\Paks\Addiction_Demo-WindowsNoEditor.pak`。
3. **合并用法与校验**：
   - 将上述两包使用 **Bandizip** 或 **7-Zip** 解压至**同一个目录**即可合并，双击 `Launch_Addiction_Demo_4.22_RTX.bat` 启动。
   - Windows PowerShell 校验：
     ```powershell
     Get-FileHash .\Addiction_Demo_*.7z -Algorithm SHA256
     ```
     对照 Release 附带的 `SHA256SUMS.txt` 确认无损坏。

---

## 五、Linux 64 位原生启动器与 `.deb` 一体包（Debian / Ubuntu / Kubuntu amd64）

仓库 [`linux/`](linux/) 目录提供基于 **C++26（`-std=c++26 -m64`）+ GTK3** 的原生 Linux 启动器与打包源码（[自定义许可](LICENSE)）：

- **组件**：
  - `/usr/bin/addiction-demo-4.22`：CLI 与 Proton / `umu-run` / `wine64` + VKD3D-Proton（`VKD3D_CONFIG=dxr11,dxr`、`PROTON_ENABLE_NVAPI=1`、`DXVK_NVAPI_ALLOW_OTHER_DRIVERS=1`）DX12/DXR 启动编排器：
    - 支持多根目录资源发现（未设置 `ADDICTION_DEMO_ROOT` 时优先使用用户级可写目录 `~/.local/share/addiction-demo-4.22/payload`，否则回退 `/usr/lib/addiction-demo-4.22`）。
    - 支持本地目录与分包 `.7z` 安全导入（`--import-dir <dir>`、`--import-archives <exe.7z> [pak.7z]`，通过 `fork/execve` 安全调用 `7z` 解压并自动校验目录结构与 `Addiction_Demo-Win64-Shipping.exe` RTX 修复版 SHA-256，主动识别未打补丁的 2020 原版 EXE 并给出 21 项 UAV DXR 屏障缺失告警）。
    - 支持结构化 JSON 诊断输出（`--check --json`）与 Gamescope Wayland HDR 封装启动（`--gamescope-hdr`，自动导出 `DXVK_HDR=1`、`ENABLE_HDR_WSI=1` 并调用 `gamescope --hdr-enabled -f -W <w> -H <h> --`）。
    - 自动初始化隔离可写配置 `~/.local/share/addiction-demo-4.22/SavedProfile`（或 `--hdr` / `--gamescope-hdr` 对应 `SavedHDRProfile`）并映射 Wine `Z:\` 路径。
  - `/usr/bin/addiction-demo-4.22-gui`：GTK3 深色 RTX 风格图形启动器（SDR/HDR 模式切换、Gamescope HDR 开关、分辨率预设、Runner 自动探测/选择、本地目录与分包 `.7z` 图形化导入及进度条反馈、EXE 与 PAK 双重 SHA-256 校验徽章、无头安全的 `--self-test`、配置文件重置与快捷键指引）。
- **轻量启动器包（Slim `.deb`）** `addiction-demo-4.22-slim_4.22.1-1_amd64.deb`（可通过 `bash linux/packaging/build_slim_deb.sh` 本地构建）：
  - 安装后无需 root 写入 `/usr/lib`，直接结合第四节下载的两个分包导入到用户目录并检验启动：
    ```bash
    sudo apt install ./linux/build/addiction-demo-4.22-slim_4.22.1-1_amd64.deb
    addiction-demo-4.22 --import-archives Addiction_Demo_UE4.22_RTX_Fix_EXE_Runtime.7z Addiction_Demo_UE4.22_Assets_PAK.7z
    addiction-demo-4.22 --check --json
    addiction-demo-4.22 --gamescope-hdr --res 3840x2160
    ```
  - 详见 [`linux/README.md`](linux/README.md)。
- **完整内嵌一体包（Full `.deb`）** `addiction-demo-4.22_4.22.1-1_amd64.deb`（`1,408,440,924` 字节 / `1343.19 MiB`，已完整内嵌未修改的原版 UE 4.22.1 RTX 修复版程序与 `Addiction_Demo-WindowsNoEditor.pak`）：
  - **SHA-256**：`fc95d1cd487c3f7d5b97799cbcc18ff48e0e43a4bbdc58651a9fbff89d394b3e`
  - **安装与校验**：
    ```bash
    sha256sum addiction-demo-4.22_4.22.1-1_amd64.deb
    sudo apt install ./addiction-demo-4.22_4.22.1-1_amd64.deb
    addiction-demo-4.22 --check
    ```

---

## 六、许可（License）

自有部分适用[自定义许可](LICENSE)，以 **AGPL-3.0-or-later** 为基础。**禁止商用，禁止用 Rust 改写或移植全部或部分内容。** 分发修改版须保留相同条款，分发二进制须按许可提供对应源码。通过网络提供修改版时，须向远程用户提供免费的对应源码下载。

Claude 相关限制参照 [MITNC-1.0 第 2 节](https://github.com/the-shop/mitnc/blob/main/versions/MITNC-1.0/LICENSE#L23-L79)。Anthropic、其关联方及为其利益运行的 Claude 等系统不获授权。独立用户在遵守其余条款、用途与 Anthropic 无关时可自选工具。Anthropic 不因此获得留存、训练或评测权。

适用范围为原创修复工具、启动脚本、Linux 启动器、打包代码与文档。原始 Demo 资产归米哈游、NVIDIA、《[A]ddiction》原曲创作者等相应权利人所有。第三方内容沿用各自许可。此前版本已经授予的权利不变。
