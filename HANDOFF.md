# APBU_Mods Internal Engineering Handoff

## 1. Target Binary & Runtime Profile
- **Executable**: `TrashJet-Win64-Shipping.exe` (x64, MSVC Shipping, 163 MB)
- **Engine**: `++UE5+Release-5.8-CL-58210709`
- **Graphics**: D3D12 (`IDXGISwapChain3`, 3 buffers, `DXGI_FORMAT_R10G10B10A2_UNORM` = 24)
- **Protection**: None (no EAC/BattlEye/PPL; `OpenProcess` with `PROCESS_VM_* | PROCESS_CREATE_THREAD` works un-elevated). Pak/IoStore index is AES-encrypted (`Version=12, bEncryptedIndex=1`), so runtime memory injection is strictly preferred over Pak modding.
- **Dependencies**: Vendored in `third_party/imgui` (Dear ImGui 1.92 DX12/Win32 backends) and `third_party/minhook` (x64).

---

## 2. Verified UE 5.8 Reverse-Engineered Layout & Offsets

### 2.1 Core Engine Globals & Struct Quirks (UE 5.8 vs older UE5)
| Symbol | RVA / Layout | Notes |
| :--- | :--- | :--- |
| `GNames` (`FNamePool`) | `0x09A491C0` | Unencrypted. `CurrentBlock` @ `+0x08`, `Blocks[]` @ `+0x10`. Header: `isWide = h & 1`, `len = h >> 6`, 2-byte stride. |
| `GUObjectArray::ObjObjects` | `0x09B171C0` | **UE 5.8 change**: `PreAllocatedObjects` removed and fields reordered: `+0x00 Objects**`, `+0x08 NumElements`, `+0x0C MaxElements`, `+0x10 NumChunks`, `+0x14 MaxChunks`. |
| `FUObjectItem` | `sizeof = 24` | **UE 5.8 change**: `UObject* Object` moved to **`+0x08`** (not `+0x00`). |
| `GEngine` | `0x09B9CB08` | Points to live `UGameEngine`. |
| `UObject::ProcessEvent` | `vtable[0x4A]` (74) | Verified on `Default__Object`. |
| `UStruct::SuperStruct` | `+0x40` | `Children` @ `+0x48`, `ChildProperties` @ `+0x50`, `PropertiesSize` @ `+0x58`. |
| `FProperty` | `Next` @ `+0x18` | `NamePrivate` @ `+0x20`, `ElementSize` @ `+0x34`, `Offset_Internal` @ `+0x44`, `FBoolProperty` mask bytes @ `+0x70..+0x73`. |

### 2.2 Camera, Character & Head Visibility Offsets
| Target | RVA / Offset | Purpose |
| :--- | :--- | :--- |
| `APlayerCameraManager` vtable | `0x07FE3D68` | Hook `vtable[270]` (`DoUpdateCamera(float)`). |
| `PCM::ViewTarget.Target` | `+0x0340` | Active `AActor*` (`ATJCrew`). |
| `PCM::ViewTarget.POV` | `+0x0350` | `FMinimalViewInfo` (`Location` +0x00, `Rotation` +0x18, `FOV` +0x30). |
| `PCM::CameraCachePrivate.POV` | `+0x15E0` | Final render snapshot (`FMinimalViewInfo`). |
| `AActor::RootComponent` | `+0x01B8` | `USceneComponent::RelativeLocation` @ `+0x0148`, `RelativeRotation` @ `+0x0160`. |
| `APawn::bUseControllerRotationYaw` | `+0x02B0` (`& 0x02`) | Cleared in on-foot 3rd-person for free-orient. |
| `ACharacter::Mesh` / `Movement` | `+0x0328` / `+0x0330` | `UCharacterMovementComponent::bOrientRotationToMovement` @ `+0x02F8` (`& 0x10`). |
| `ATJCharacterBase::Parts` | `+0x0798` | `TArray<USkeletalMeshComponent*>` (hair/outfit parts). |
| `ATJCrew::Cam` / `Seat` | `+0x0E00` / `+0x0E18` | `Seat` is `ATJStation*`; `Kind` @ `+0x0300` (`1` = Pilot, `2` = Co-Pilot). |
| `USkeletalMeshComponent::AnimScriptInstance` | `+0x0998` | `UTJAnimInstance::Proxy` @ `+0x0370` (`FTJAnimInstanceProxy`, size `0x6E80`). |
| `FTJAnimInstanceProxy::HeadScale` | `+0x5740` (`FVector`) | Forced to `(0.001, 0.001, 0.001)` in 1st-person; `(1, 1, 1)` in 3rd-person. |
| `UMeshComponent::OverrideMaterials` | `+0x0578` | `UMaterialInstance::ScalarParameterValues` @ `+0x01F0` (stride 36B). |
| Face cutout sphere param | `FPOn` (`float`) | `1.0` = 15cm sphere cutout around `FPEye`; set `0.0` per-frame in 3rd-person via `MaterialInstanceDynamic::SetScalarParameterValue`. |

### 2.3 Binary Patches (All Verified & Restored on 1st-Person / Unload)
1. **Head-Shrink Bypass (`RVA 0x0491CC80`)**:
   - Original: `74 1F` (`jz +0x1F` right after `cmp byte ptr [rbx+0x115C], 0`, before writing `0.001` to `[rbx+0x5740..0x5750]`).
   - Patched in 3rd-person: `EB 1F` (`jmp +0x1F`) + immediate write `(1, 1, 1)` to `proxy + 0x5740`.
2. **Pilot Seat ±125° Yaw Clamp Bypass (`RVA 0x049EDBEB` & `0x049EDBFA`)**:
   - Original: `F2 0F 5D 15 25 E3 9D 03` (`minsd xmm2, +125.0`) + 7B `lea rdi, [rbx+0x2D8]` (MUST PRESERVE!) + `F2 0F 5F 15 F6 B1 C0 03` (`maxsd xmm2, -125.0`).
   - Patched ONLY when `piloting && thirdPerson`: NOP the two 8-byte `minsd`/`maxsd` instructions; restore exact original bytes on 1st-person, seat exit, or unload.

### 2.4 MFD Telemetry Structs
- **`ATJPlane` (`TJPlane + 0x02CC`, `FTJFlight`, 104B)**:
  - `X(+0x00), Y(+0x04), Alt(+0x08), Heading(+0x0C), APHeading(+0x10), APAltitude(+0x14), Pitch(+0x18), Roll(+0x1C), Speed(+0x20), VS(+0x24), Throttle(+0x28), Fuel(+0x2C), Hull(+0x30), Turb(+0x34), GLoad(+0x38), IceL(+0x40), IceR(+0x44), YokeX(+0x48), YokeY(+0x4C), DestX(+0x50), Weather(+0x54), WeatherPower(+0x58), OffRoute(+0x5C)`.
  - Flags `+0x64`: `bAirborne(0x01), bGear(0x02), bFlaps(0x04), bAP(0x08), bBelt(0x10), bPower(0x20), bEng0(0x40), bEng1(0x80)`.
  - Flags `+0x65`: `bStall(0x01), bCrashed(0x02), bLanded(0x04), bSmooth(0x08), bDoorOpen(0x10), bDitched(0x20), bBoost(0x40), bGpws(0x80)`.
  - Threat radar: `ThreatKind(+0x350)`, `ThreatPos(+0x358, FVector)`.
- **`ATJGameState` (`+0x0311 Phase`, `+0x0358 Active` = `FTJContract` 72B)**:
  - `DistanceKm(+0x04), RidgeX(+0x14), RidgeAlt(+0x18), Cells(+0x28, TArray<FTJWeatherCell> 20B), Way(+0x38, TArray<FVector2D> 16B)`.

---

## 3. Architecture & Critical Gotchas (Read Before Editing)

1. **Delta-Undo on `ViewTarget.POV` (NOT Absolute Restore)**:
   - `DoUpdateCamera` reads `ViewTarget.POV.Location` as input and later syncs it to `CameraCachePrivate.POV`.
   - Always compute `dx/dy/dz` relative to **`vtPov->Location`** (never `cachePov->Location`, which causes a 2-frame cockpit ↔ plane ping-pong flicker!), apply to both `vtPov` and `cachePov`, and **subtract** `g_LastVtDx/Dy/Dz` from `vtPov->Location` at the start of the next `DoUpdateCamera`.
   - Never overwrite `vtPov->Location` with an absolute saved coordinate, or walking movement deltas are erased and the camera freezes in place.
2. **Thread Separation**:
   - All UE5 `UObject` / `ProcessEvent` / `LineTraceSingle` / telemetry reads run strictly on the **GameThread** inside `Hook_DoUpdateCamera`.
   - The D3D12 **RenderThread** (`Hook_Present`) only reads `mfd::TelemetryStore::Get().Snapshot()` under a short mutex — zero UE memory touches on the RenderThread.
3. **D3D12 Safe Hot-Unload**:
   - Only capture `ID3D12CommandQueue` when `GetDesc().Type == D3D12_COMMAND_LIST_TYPE_DIRECT`.
   - On unload (`End` or `Injector.exe --unload`): set `g_ShuttingDown`, wait for `g_InFlight == 0`, disable/remove MinHook hooks, `WaitForGpu()` via `ID3D12Fence`, shutdown ImGui DX12/Win32, release all COM resources, restore all patches/vtable slots, then `FreeLibraryAndExitThread`.
4. **Chinese MSVC + Ninja `/showIncludes` Pitfall**:
   - Ninja expects English `Note: including file:` while Chinese MSVC prints `注意: 包含文件:`, so editing **only** a `.h` file (like `ue58.h`) without touching a `.cpp` file may skip recompiling `.cpp`. Always touch the `.cpp` or run a clean build when changing header-only constants.
5. **Log File Sharing**:
   - Always open `apbu_mod.log` and `config.ini` with `_fsopen(..., _SH_DENYNO)` so PowerShell `Get-Content` can tail logs while injected.

---

## 4. File Map
- `CMakeLists.txt` — Builds `APBUMod.dll` (ImGui + MinHook + d3d12/dxgi) and `Injector.exe`.
- `src/ue58.h` — UE 5.8 reflection helpers, RVAs, struct offsets.
- `src/mod_main.cpp` — Camera hook (`DoUpdateCamera`), character/plane 3rd-person, head/cutout/yaw patches, telemetry sampler, hotkey thread (`CapsLock`, `F4`, `End`).
- `src/dx12_overlay.h/.cpp` — MinHook D3D12 `Present`/`ResizeBuffers`/`ExecuteCommandLists` + ImGui 1.92 SRV pool + GPU-fenced shutdown.
- `src/mfd_data.h` — `FlightTelemetry` struct & mutex-guarded `TelemetryStore`.
- `src/mfd_ui.h/.cpp` — Transparent MSFS split HUD (Bottom-Left: 16:9 Heading-Up ND + VSD + IAS + circular Attitude/HDG + ALT/VS; Bottom-Right: THR + E1/E2 + 3-green GEAR/FLAPS + FUEL/HULL + warnings) with `960p` proportional scaling and center-16:9 ultrawide safe-zone.
- `src/injector.cpp` — External injector (`--inject`, `--unload`, `--reload` via `Local\APBUMod_UnloadEvent`).
- `tools/inspect_ue.py` — External live-memory UE 5.8 class/property/struct inspector.

---

## 5. Recommended Next Steps (When Resuming)
1. **Patch Resilience (AOB Pattern Scanning)**: Replace hardcoded RVAs (`GNames`, `GObjects`, `PCM_VTABLE`, `0x0491CC80`, `0x049EDBEB/BFA`) with `.text` signature scans so the mod survives future Steam Demo / Full Release updates automatically.
2. **Optional In-Game Config UI**: Add an interactive toggle key (e.g. `F2`) that enables ImGui mouse capture to drag/tune presets live instead of editing `config.ini`.
3. **ND Scale / Zoom & Extra Cockpit Readouts**: Verify `Waypoints` / `WeatherCells` live during an active flight in storm/mountain contracts and tune `viewRange` if needed.
