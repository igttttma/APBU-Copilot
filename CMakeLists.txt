cmake_minimum_required(VERSION 3.20)
project(APBU_Mods LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(IMGUI_DIR   "${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui")
set(MINHOOK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/minhook")

add_library(APBUMod SHARED
    src/mod_main.cpp
    src/dx12_overlay.cpp
    src/mfd_ui.cpp

    # Dear ImGui core + DX12/Win32 backends
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_win32.cpp
    ${IMGUI_DIR}/backends/imgui_impl_dx12.cpp

    # MinHook (x64)
    ${MINHOOK_DIR}/src/buffer.c
    ${MINHOOK_DIR}/src/hook.c
    ${MINHOOK_DIR}/src/trampoline.c
    ${MINHOOK_DIR}/src/hde/hde64.c
)

target_include_directories(APBUMod PRIVATE
    src
    ${IMGUI_DIR}
    ${IMGUI_DIR}/backends
    ${MINHOOK_DIR}/include
)
target_compile_definitions(APBUMod PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(APBUMod PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
target_link_libraries(APBUMod PRIVATE d3d12 dxgi)

add_executable(Injector
    src/injector.cpp
)
target_compile_definitions(Injector PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
