# [A]ddiction_Demo

> 《Addiction Fuka 实时光线追踪 Demo》（2020）现代 RTX 显卡兼容性修复归档（UE 4.22.1 原汁原味修复版）与 UE 5.8.4 原生重构工程仓库。  
> *(注：受 GitHub URL 字符规则限制，仓库路径为 `zybin7890/Addiction_Demo`，标题与 Release 保留原作标准命名 `[A]ddiction_Demo`。)*

---

## 一、原作信息与致谢（Original Credits）

本项目的所有修复补丁、迁移插件与工具脚本仅用于技术研究、历史归档与现代 GPU 兼容性延续。**原始 Demo 美术资产、角色模型、动画、音乐与着色器版权均归原作者与版权方所有：**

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

## 二、为什么需要这个项目？（现代显卡问题根因）

2020 年原版可执行程序在当代 NVIDIA RTX 40 / 50 系显卡（如 RTX 5070 Ti Laptop + 新版 D3D12 驱动）直接运行时，会出现三类严重画面损坏：
1. **角色脸部大面积黑块**：DXR 环境遮蔽（`OcclusionMask` / `HitDistance`）在只读状态被当作 UAV 写入，产生 `NaN` 并经时域滤波污染肤色；
2. **蓝色舞台大面积白爆**：DXR 间接光照（2 张 `GlobalIlluminationTexture`）缺少 UAV 状态切换屏障，导致叠加后像素线性值异常冲高至 `(13648, 13576, 13248)` 并触发泛光过曝；
3. **橙色舞台地板频繁闪白**：6 张光追阴影输出纹理（`RWOcclusionMaskUAV`）、`PXReflection`（5 张）与 `PXTranslucency`（6 张）跨 Pass 读写缺少屏障。

---

## 三、版本与改动说明

### 版本 1：`Addiction_Demo_UE4.22_RTX_Fix`（UE 4.22.1 原汁原味修复版）

这是**完整保留 2020 年原版全部效果、物理与资产**的可玩运行包，唯一改动位于底层 D3D12 资源屏障：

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

### 版本 2：`Addiction_Demo_UE5.8.4_OriginalPort`（UE 5.8.4 原生可编辑重制工程）

为了保留源码级研究与后续可扩展能力，将原版演出资产与管线迁移至 **Unreal Engine 5.8.4** 可编辑工程（当前与 4.22 修复版共同维护于本仓库）：

- **自研重构 C++ 插件（共 12 个）**：
  - `OriginalFukaSurface`、`OriginalFukaAnimation`、`OriginalFukaClock`、`OriginalStageAnimation`、`OriginalLightControl`、`OriginalPerformance`、`OriginalHDRObserve`、`OriginalPXAO`、`OriginalPXScene`、`OriginalFaceReplay`、`OriginalMaterialCatalog`、`OriginalNiagaraAuthoring`
- **资产与管线迁移**：
  - `0 -> 249.000s` 完整 `Level_MMD` 主演出（143 相机 / 148 切镜、原曲 PCM 音频与动态光源同步）；
  - 85 个舞台静态网格与 424 处舞台材质槽复原、`AF_Core_Anim_20` 核心展开机构、Niagara 粒子；
  - 200 骨符华模型（`SK_Fuka1012_003`、`Ani_Fuka_Ani` 2,166,389 骨骼键、25 个 Morph Target 与 14 条面部曲线、14 槽定制材质覆盖）；
  - 面向 UE 5.8.4 ACES / scRGB HDR 管线的舞台表面、聚光灯与色阶光度校准。
- **与 UE 4.22.1 修复版的关系**：
  - **想要 100% 原生物理（`PXDynamicBone`）与 2020 定制 DXR 原味体验**：首选 `Addiction_Demo_UE4.22_RTX_Fix`。
  - **想要在现代 UE 5.8.4 编辑器中打开场景、查资产或做二次开发与光度对照**：使用 `Addiction_Demo_UE5.8.4_OriginalPort`（全片 `0 -> 249.000s` HDR scRGB 与 SDR 双模验收已全部通过 `all_pass: true`，`424` 个舞台材质槽与 `14` 个角色材质槽零错漏，已随 Release `v1.0.0` 发布，源码同步位于仓库 [`ue58/`](ue58/) 目录）。

---

## 四、分包下载与极限压缩解压说明（EXE/运行库 与 素材包分开上传）

为方便已有原版资源的用户快速更新，并适配 GitHub Releases 单文件 `2.0 GiB` 上限，两个版本均采用 **Bandizip 极限 7z 压缩（`-fmt:7z -l:9`）**，并将 **程序/代码部分** 与 **素材包部分** 独立上传：

### 1. UE 4.22.1 RTX 修复版
- **程序与启动包** `Addiction_Demo_UE4.22_RTX_Fix_EXE_Runtime.7z`（`50.68 MB`）：
  - 包含修复后的 `Addiction_Demo-Win64-Shipping.exe`、`Addiction_Demo.exe`、`Engine\` 运行库、`Launch_Addiction_Demo_4.22_RTX.bat`、`README.md`、`LICENSE`。
  - *若你本机已有原版 2020 Demo，只需下载这一个几十 MB 的修复包，覆盖解压到原目录或把原版 `Addiction_Demo-WindowsNoEditor.pak` 放入 `Addiction_Demo\Content\Paks\` 即可！*
- **原版素材包** `Addiction_Demo_UE4.22_Assets_PAK.7z`（`1295.16 MB`，单文件无需分卷）：
  - 包含原版未修改的 `Addiction_Demo\Content\Paks\Addiction_Demo-WindowsNoEditor.pak`。
- **合并用法**：将上述程序包与素材包使用 Bandizip 或 7-Zip **解压至同一个目录**即可合并，随后双击 `Launch_Addiction_Demo_4.22_RTX.bat` 运行。

### 2. UE 5.8.4 `OriginalPort` 重制版
- **工程代码、插件与编译产物包** `Addiction_Demo_UE5.8.4_EXE_Binaries_Plugins.7z`（`0.54 MB`）：
  - 包含 `OriginalPort.uproject`、`Config\`、`Binaries\`、全部 12 个自研 C++ 插件（含 `Source\`、`Shaders\`、预编译 `Binaries\`）、`Renderer\FukaForward\tone-slot-map.json`、`Performance\Play-LevelMMD.ps1`、`Rebuild.ps1`、`build_assets.py`、`LICENSE`。
- **重制版资产与素材包** `Addiction_Demo_UE5.8.4_Assets_Content.7z`（`564.97 MB`，单文件无需分卷）：
  - 包含 `Content\` 资产（`.uasset` / `.umap`）、`Plugins\OriginalFukaSurface\Resources\`、`Plugins\OriginalPXAO\Shaders\Bytecode\` 及 `Renderer\FukaForward\Textures\`。
- **合并用法**：将两包**解压至同一个 `OriginalPort\` 文件夹**即可使用 UE 5.8.4 打开或通过 `Performance\Play-LevelMMD.ps1` 进行全片 HDR/SDR 播放与无头验证。

### 3. 完整性校验（Windows PowerShell）
```powershell
Get-FileHash .\Addiction_Demo_*.7z* -Algorithm SHA256
```
对照 Release 附带的 `SHA256SUMS.txt` 校验。建议使用 **Bandizip** 或 **7-Zip** 解压。

---

## 五、开源协议（License）

本仓库中的兼容性修复脚本、启动封装、UE 5.8.4 重构 C++ 插件代码及文档遵循 **[MIT License](LICENSE)** 开源；原始游戏/Demo 素材知识产权仍归米哈游、NVIDIA 及《[A]ddiction》原曲创作者所有。
