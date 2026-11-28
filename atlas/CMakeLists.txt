cmake_minimum_required(VERSION 3.20)
project(ProjectAtlas LANGUAGES CXX)

# Project Atlas: research and (later) runtime extension framework for Fallout 4.
# Every library here is dependency-free, portable C++20 and independently testable.
# Nothing in this tree installs hooks or touches the game process.

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    add_compile_options(/W4 /permissive- /utf-8)
else()
    add_compile_options(-Wall -Wextra -Wpedantic -Wconversion -Wshadow)
endif()

# Atlas.FormID - FormID encoding, decoding and translation (no dependencies).
add_library(atlas_formid formid/src/formid.cpp)
target_include_directories(atlas_formid PUBLIC formid/include)

# Atlas.Core - runtime/version identification and the version-specific address database.
add_library(atlas_core core/src/address_db.cpp core/src/runtime.cpp core/src/signatures.cpp core/src/hook_gate.cpp)
target_include_directories(atlas_core PUBLIC core/include)

# Atlas.Diagnostics - structured [ATLAS] logging with per-channel switches (no hooks).
add_library(atlas_diagnostics diagnostics/src/diagnostics.cpp)
target_include_directories(atlas_diagnostics PUBLIC diagnostics/include)

# Atlas.Research - plugin file reader and load-order index projection (offline, read-only).
add_library(atlas_research research/src/plugin_file.cpp research/src/load_order.cpp)
target_include_directories(atlas_research PUBLIC research/include)
target_link_libraries(atlas_research PUBLIC atlas_formid)

# Research CLI.
add_executable(atlas-inspect tools/atlas-inspect/main.cpp)
target_link_libraries(atlas-inspect PRIVATE atlas_research atlas_core atlas_diagnostics atlas_formid)

# Tests: one executable per component so each stays independently testable.
enable_testing()
foreach(component formid core diagnostics research)
    add_executable(test_${component} tests/test_${component}.cpp)
    target_include_directories(test_${component} PRIVATE tests)
    target_link_libraries(test_${component} PRIVATE atlas_${component})
    add_test(NAME atlas.${component} COMMAND test_${component})
endforeach()
target_compile_definitions(test_core PRIVATE ATLAS_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")
