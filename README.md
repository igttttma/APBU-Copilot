<p align="center">
  <img src="assets/copilot_icon.png" alt="APBU Copilot" width="96" />
</p>

<h1 align="center">APBU Copilot</h1>

<p align="center">
  <strong>All Passengers Buckle Up Demo</strong> 单文件运行时辅助工具（视角切换 · 玻璃座舱 HUD · 掉舱自动救援 · 房主现金辅助）<br/>
  Standalone runtime companion mod & launcher for <em>All Passengers Buckle Up Demo</em> (UE 5.8, D3D12).
</p>

---

## 简介

**APBU Copilot** 是一个面向 *All Passengers Buckle Up Demo*（`TrashJet-Win64-Shipping.exe`）的轻量化运行时辅助工具。**不修改游戏目录任何文件**，全部逻辑打包为单个 **`APBUCopilot.exe`**，启动游戏后点击 **加载到游戏** 即可生效，支持随时关闭卸载或重新加载。

## 下载与使用

1. 前往 [Releases](https://github.com/igttttma/APBU-Copilot/releases) 下载单文件 **`APBUCopilot.exe`**（已内嵌 `APBUMod.dll` 与静态运行库，无需额外文件）。
2. 启动游戏 *All Passengers Buckle Up Demo*。
3. 运行 `APBUCopilot.exe`，检测到游戏进程后点击 **加载到游戏**。
   - 右上角支持切换启动器界面语言（**中 / EN**）。
   - 若游戏推送更新导致指纹变化，界面会显示版本变更提示。
   - 配置与日志自动保存在 `%LOCALAPPDATA%\APBUCopilot\`（`config.ini`、`apbu_copilot.log`）。

## 功能一览

### 1. 第一 / 第三人称自由视角（人物 & 飞机自动切换）
- **单键三段循环**：近景第三人称 → 远景第三人称 → 恢复第一人称。
- **步行状态**：自由转向、机舱防穿墙弹簧臂、完整恢复头部/头发模型，切回第一人称自动还原。
- **驾驶状态**：进入主驾 / 副驾座自动切换为以飞机中心为锚点的 360° 外部全景视角，离座自动切回人物视角。
- 视角距离与高度可在 `%LOCALAPPDATA%\APBUCopilot\config.ini` 中自定义。

### 2. 玻璃座舱航电 HUD 叠加层
- **自动场景判定**：仅在进入局内游玩时自动显示，主菜单自动隐藏，鼠标穿透不干扰操作。
- **双语自动适配**：跟随游戏内语言自动切换中文 / 英文（其他语言默认英文）。
- **左下角仪表**：机头朝上（Heading-Up）ND 航图与气象雷达、VSD 航程/高度剖面、空速表 `IAS`、人工地平仪与航向 `HDG`、高度 / 垂直速度 `ALT / VS`。
- **右下角仪表与按键提示**：油门表 `THR`、双发状态、起落架 `GEAR` / 襟翼 `FLAPS`、燃油与机身耐久 `FUEL / HULL`、失速/拉起告警，以及实时快捷键状态与自动救援冷却倒计时。
- **全分辨率 & 超宽屏适配**：自动适配 720p / 1080p / 1440p / 4K 与超宽屏安全区。

### 3. 掉出舱外自动救援（单人 / 房主 / 客机通用）
- 开启后实时监测角色位置，若意外掉出舱外将自动触发拉回，避免直接判死。
- 受游戏原生机制限制，单次拉回后有 **30 秒冷却时间**，右下角 HUD 会实时显示倒计时，冷却结束后自动恢复可用。

### 4. 房主 / 单人现金辅助
- 按键立即 **现金 +1000**。
- 仅在单人模式或联机房主（Host）身份下可用；作为客机加入他人房间时会自动置灰并禁用。

## 快捷键与手柄说明

| 键盘 | 手柄（XInput） | 功能 |
| :--- | :--- | :--- |
| **`F1`** | **十字键 `↑`** | 循环切换第一 / 第三人称视角 |
| **`F6`** | **十字键 `↓`** | 开关自动救援（掉出舱外自动拉回，30s 冷却） |
| **`F8`** | **十字键 `→`** | 现金 +1000（仅单人 / 房主可用） |

## 架构概览

```text
├── .github/workflows/release.yml   # 手动触发的 Windows Release 单文件构建与发布工作流
├── assets/                         # 应用图标（透明矢量姿态仪 .ico / .png）
├── src/
│   ├── copilot_launcher.cpp        # 极简 Win32/GDI+ 单文件启动器（自动释放内嵌 DLL）
│   ├── copilot.rc                  # 资源脚本（嵌入图标与 APBUMod.dll）
│   ├── mod_main.cpp                # 模块生命周期与主线程调度
│   ├── core/                       # UE 5.8 特征码扫描/反射 (ue58)、状态总线 (state_bus)、配置与日志
│   ├── mods/                       # 视角、遥测、自动救援、经济与键鼠/手柄输入模块
│   └── overlay/                    # D3D12 + Dear ImGui 统一叠加层与 HUD 组件
└── third_party/                    # imgui & minhook submodules
```

## 从源码构建

### 环境要求
- Windows x64 + Visual Studio（MSVC C++20）
- CMake ≥ 3.20 + Ninja

### 本地编译
```powershell
git clone --recursive https://github.com/igttttma/APBU-Copilot.git
cd APBU-Copilot

# 在 x64 Native Tools Command Prompt (或加载 vcvars64.bat) 中执行：
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --target APBUCopilot
```

构建完成后，单文件成品位于 `build/APBUCopilot.exe`。

### GitHub Actions 发布
仓库内置手动触发工作流 [.github/workflows/release.yml](.github/workflows/release.yml)：在 Actions 页面点击 **Run workflow** 并填写版本号（如 `1.0`），即可自动编译 Release 单文件并创建对应 Tag 的 GitHub Release。
