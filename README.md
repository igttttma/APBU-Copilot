# APBU_Mods — All Passengers Buckle Up Demo (UE 5.8) 热注入 Mod

无侵入式 C++ 热注入 Mod 框架，**不修改游戏目录任何文件**，支持随时注入、热卸载与热重载。

## 目标环境
- 进程：`TrashJet-Win64-Shipping.exe`（x64 Shipping）
- 引擎：Unreal Engine 5.8（`++UE5+Release-5.8-CL-58210709`）
- 渲染：D3D12（无反作弊，Pak 索引加密，纯内存反射 + Hook）

## 已实现功能
1. **热注入 / 热卸载底座**（[injector.cpp](src/injector.cpp)）
   - 注入：`build\Injector.exe`
   - 热卸载：`build\Injector.exe --unload`（或游戏内按 `End`）
   - 热重载：`build\Injector.exe --reload`
2. **真·第三人称视角（人物 + 飞机自动切换）**（[mod_main.cpp](src/mod_main.cpp)）
   - **`CapsLock`** 单键三段循环：**近景第三人称 → 远景第三人称 → 恢复第一人称**。
   - **步行状态**：自动解锁角色自由转向（`bUseControllerRotationYaw = false` + `bOrientRotationToMovement = true`）、开启机舱防穿墙弹簧臂（`LineTraceSingle`）、原生恢复头部/头发模型（跳过 `FTJAnimInstanceProxy` 缩头逻辑）并关闭脸部 15cm 挖洞球（`FPOn = 0`）；切回第一人称自动还原。
   - **驾驶飞机状态**：自动检测主驾/副驾座（`TJCrew->Seat` 的 `TJStation.Kind == 1 || 2`），自动切换为以 `TJPlane` 机身中心为锚点的外部全景视角（近景 24m / 远景 38m），自动解除驾驶座 ±125° 偏航限位实现 **360° 自由环绕飞机**；离座自动切回人物第三人称。
   - 预设距离/高度可在 [config.ini](config.ini) 中调整（`NearDistance / NearHeight / FarDistance / FarHeight / PlaneNearDistance / PlaneNearHeight / PlaneFarDistance / PlaneFarHeight`）。
3. **MSFS 风格全透明分栏玻璃座舱 MFD HUD**（[dx12_overlay.cpp](src/dx12_overlay.cpp)、[mfd_ui.cpp](src/mfd_ui.cpp)）
   - **`F4`** 显示 / 隐藏，鼠标穿透不挡操作。
   - **左下角**：16:9 机头朝上（Heading-Up）ND 航图与气象雷达（3 圈完整半圆、航路点、风暴团、威胁点）+ VSD 航程/高度剖面条（小飞机进度图标 + 山脊地形）+ 弧形空速表 `IAS` + 纯圆形人工地平仪与航向 `HDG` + `ALT / VS / AP`。
   - **右下角**：弧形油门表 `THR` + 双发 `E1/E2` + `GEAR`（三绿灯）/ `FLAPS` + `AP / DOOR / ICE / BELT` + `FUEL / HULL` 进度条 + `STALL / PULL UP` 主告警。
   - **全分辨率 & 超宽屏适配**：以 `960p` 为 `1.0×` 基准等比缩放（适配 `720p/1080p/1440p/4K` 及各 DPI）；超宽屏（>16:9）自动约束在居中 16:9 安全区的左下与右下。

## 快捷键总览
| 按键 | 功能 |
| :--- | :--- |
| `CapsLock` | 第三人称三段循环（近景 → 远景 → 恢复第一人称，驾驶位自动切飞机全景） |
| `F4` | 显示 / 隐藏 MSFS 风格 MFD 仪表盘 |
| `End` | 还原全部 Hook 与状态并热卸载 Mod DLL |

## 编译
```cmd
"D:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
cmake -S d:\APBU_Mods -B d:\APBU_Mods\build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build d:\APBU_Mods\build
```
