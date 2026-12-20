cmake_minimum_required(VERSION 3.20)
project(ProjectAtlas LANGUAGES CXX)

# Project Atlas: research and (later) runtime extension framework for Fallout 4.
# Every library here is dependency-free, portable C++20 and independently testable.
# Only AtlasDiagnostics.dll touches the game process; its one hook (A3 lookup trace) is opt-in and gated.

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# Static CRT: the plugin DLL must not depend on a Visual C++ redistributable being installed.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

if(MSVC)
    add_compile_options(/W4 /permissive- /utf-8)
else()
    add_compile_options(-Wall -Wextra -Wpedantic -Wconversion -Wshadow)
endif()

# Atlas.FormID - FormID encoding, decoding and translation (no dependencies).
add_library(atlas_formid formid/src/formid.cpp)
target_include_directories(atlas_formid PUBLIC formid/include)

# Atlas.Core - runtime/version identification and the version-specific address database.
add_library(atlas_core core/src/address_db.cpp core/src/runtime.cpp core/src/signatures.cpp core/src/hook_gate.cpp core/src/hook_site.cpp)
target_include_directories(atlas_core PUBLIC core/include)

# Atlas.Diagnostics - structured [ATLAS] logging with per-channel switches (no hooks).
add_library(atlas_diagnostics diagnostics/src/diagnostics.cpp)
target_include_directories(atlas_diagnostics PUBLIC diagnostics/include)

# Atlas.Research - plugin file reader and load-order index projection (offline, read-only).
add_library(atlas_research research/src/plugin_file.cpp research/src/load_order.cpp research/src/save_scan.cpp research/src/a4_plan.cpp)
target_include_directories(atlas_research PUBLIC research/include)
target_link_libraries(atlas_research PUBLIC atlas_formid)

# Atlas.PluginManager (observer) - reads the engine's loaded-file lists through an abstract, read-only memory
# reader and compares them with the Atlas.Research projection. Portable; tested on fake memory.
add_library(atlas_pluginmanager pluginmanager/src/observer.cpp)
target_include_directories(atlas_pluginmanager PUBLIC pluginmanager/include)
target_link_libraries(atlas_pluginmanager PUBLIC atlas_research)

# Atlas Diagnostics plugin core (milestone A2, passive: no hooks, no game-memory writes). Portable logic.
add_library(atlas_f4se f4se/src/diagnostics_plugin.cpp f4se/src/address_probe.cpp f4se/src/lookup_trace.cpp f4se/src/code_compare.cpp)
target_include_directories(atlas_f4se PUBLIC f4se/include)
target_link_libraries(atlas_f4se PUBLIC atlas_pluginmanager atlas_core atlas_diagnostics)

# Research CLI.
add_executable(atlas-inspect tools/atlas-inspect/main.cpp)
target_link_libraries(atlas-inspect PRIVATE atlas_research atlas_core atlas_diagnostics atlas_formid)

# Tests: one executable per component so each stays independently testable.
enable_testing()
foreach(component formid core diagnostics research f4se)
    add_executable(test_${component} tests/test_${component}.cpp)
    target_include_directories(test_${component} PRIVATE tests)
    target_link_libraries(test_${component} PRIVATE atlas_${component})
    add_test(NAME atlas.${component} COMMAND test_${component})
endforeach()
target_compile_definitions(test_core PRIVATE ATLAS_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")

# Windows only: the F4SE plugin DLL and the fake-F4SE host that smoke-tests it in CI.
if(WIN32)
    # The real hook primitives (A3 lookup trace): allocate near, write stub, atomic entry swap, detour.
    add_library(atlas_f4se_win STATIC f4se/src/win_trace_host.cpp)
    target_link_libraries(atlas_f4se_win PUBLIC atlas_f4se)

    add_library(AtlasDiagnostics SHARED f4se/src/dll_main.cpp)
    target_link_libraries(AtlasDiagnostics PRIVATE atlas_f4se atlas_f4se_win shell32 ole32 bcrypt)
    set_target_properties(AtlasDiagnostics PROPERTIES PREFIX "")   # MinGW would add "lib"
    # Ship the address database beside the DLL, exactly as it is laid out in Data\F4SE\Plugins.
    add_custom_command(TARGET AtlasDiagnostics POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/data/addresses
                $<TARGET_FILE_DIR:AtlasDiagnostics>/AtlasDiagnostics/addresses
        COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/data/signatures
                $<TARGET_FILE_DIR:AtlasDiagnostics>/AtlasDiagnostics/signatures
        COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/data/hooksites
                $<TARGET_FILE_DIR:AtlasDiagnostics>/AtlasDiagnostics/hooksites)

    # Real patching on a synthetic function (never the game): install, pass-through, race, refusals.
    add_executable(test_hook_win tests/test_hook_win.cpp)
    target_include_directories(test_hook_win PRIVATE tests)
    target_link_libraries(test_hook_win PRIVATE atlas_f4se_win)
    add_test(NAME atlas.hook-win COMMAND test_hook_win)

    add_executable(f4se-host tools/f4se-host/main.cpp)
    target_include_directories(f4se-host PRIVATE f4se/include)
    add_dependencies(f4se-host AtlasDiagnostics)
    if(MINGW)
        target_link_options(f4se-host PRIVATE -municode)   # wmain entry point
    endif()
    add_test(NAME atlas.f4se-host COMMAND f4se-host $<TARGET_FILE:AtlasDiagnostics> ${CMAKE_CURRENT_BINARY_DIR}/f4se-host-test.log)
endif()
