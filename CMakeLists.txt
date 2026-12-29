cmake_minimum_required(VERSION 3.25)
project(reflet-cli VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(FetchContent)

option(REFLET_CLI_LITE_ONLY "Build only zero-dependency reflet-tool lite binary" OFF)
option(REFLET_CLI_BUILD_TESTS "Build standalone CTest suite for reflet-cli" ON)
option(REFLET_OFFLINE "Disable FetchContent network downloads" OFF)
set(REFLET_GIT_ORG "reflet-cpp" CACHE STRING "GitHub organization for Reflet repositories")

set(REFLET_FPAK_DIR "" CACHE PATH "Explicit path to standalone fpak repository")
set(REFLET_FMTS_DIR "" CACHE PATH "Explicit path to standalone fmts repository")
set(REFLET_OTA_DIR "" CACHE PATH "Explicit path to standalone reflet-ota repository")

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

# Zero-dependency C++23 core library and lite `reflet-tool` executable.
# Defined before any dependency resolution, FetchContent, or template embedding.
add_library(reflet_tool_core STATIC
  src/tool/sha256.cpp
  src/tool/process_runner.cpp
  src/tool/shader_block_parser.cpp
  src/tool/shader_lowerer.cpp
  src/tool/shader_codegen.cpp
  src/tool/shader_cache_compiler.cpp
  src/tool/tool_cli.cpp
)
target_include_directories(reflet_tool_core
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
if(MSVC)
  target_compile_options(reflet_tool_core PRIVATE /W4 /EHsc /utf-8 /Os /Gy /GR-)
  target_compile_definitions(reflet_tool_core PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
else()
  target_compile_options(reflet_tool_core PRIVATE -Wall -Wextra -Wpedantic -Os -ffunction-sections -fdata-sections -fno-rtti)
endif()

add_executable(reflet-tool src/tool/main_lite.cpp)
target_link_libraries(reflet-tool PRIVATE reflet_tool_core)
if(MSVC)
  target_compile_options(reflet-tool PRIVATE /W4 /EHsc /utf-8 /Os /Gy /GR-)
  target_link_options(reflet-tool PRIVATE /OPT:REF /OPT:ICF)
else()
  target_compile_options(reflet-tool PRIVATE -Wall -Wextra -Wpedantic -Os -ffunction-sections -fdata-sections -fno-rtti)
  if(APPLE)
    target_link_options(reflet-tool PRIVATE -Wl,-dead_strip)
  else()
    target_link_options(reflet-tool PRIVATE -Wl,--gc-sections)
  endif()
endif()

if(REFLET_CLI_LITE_ONLY)
  if(REFLET_CLI_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
  endif()
  return()
endif()

# 4-tier zero-conflict dependency cascade:
#   explicit override -> in-tree submodule (third_party/<name>) -> sibling (../<name>)
#   -> find_package(<pkg> CONFIG QUIET) -> FetchContent (when NOT REFLET_OFFLINE)
function(_reflet_cli_resolve_dep dep_name target_alias explicit_var pkg_name repo_name)
  if(TARGET ${target_alias})
    return()
  endif()

  set(_explicit "${${explicit_var}}")
  if(NOT "${_explicit}" STREQUAL "")
    if(EXISTS "${_explicit}/CMakeLists.txt")
      add_subdirectory("${_explicit}" "${CMAKE_BINARY_DIR}/_deps/${dep_name}" EXCLUDE_FROM_ALL)
      return()
    endif()
    message(FATAL_ERROR "${explicit_var} was explicitly set to '${_explicit}', which has no CMakeLists.txt.")
  endif()

  set(_submodule "${CMAKE_CURRENT_SOURCE_DIR}/third_party/${repo_name}")
  if(EXISTS "${_submodule}/CMakeLists.txt")
    add_subdirectory("${_submodule}" "${CMAKE_BINARY_DIR}/_deps/${dep_name}" EXCLUDE_FROM_ALL)
    return()
  endif()

  set(_sibling "${CMAKE_CURRENT_SOURCE_DIR}/../${repo_name}")
  if(EXISTS "${_sibling}/CMakeLists.txt")
    add_subdirectory("${_sibling}" "${CMAKE_BINARY_DIR}/_deps/${dep_name}" EXCLUDE_FROM_ALL)
    return()
  endif()

  find_package(${pkg_name} CONFIG QUIET)
  if(TARGET ${target_alias})
    return()
  endif()

  if(REFLET_OFFLINE)
    message(FATAL_ERROR "Dependency '${dep_name}' not found locally and REFLET_OFFLINE=ON.")
  endif()

  FetchContent_Declare(
    ${dep_name}
    GIT_REPOSITORY "https://github.com/${REFLET_GIT_ORG}/${repo_name}.git"
    GIT_TAG main
    GIT_SHALLOW TRUE
  )
  FetchContent_MakeAvailable(${dep_name})
endfunction()

_reflet_cli_resolve_dep(fpak fpak::fpak REFLET_FPAK_DIR fpak fpak)
_reflet_cli_resolve_dep(fmts fmts::fmts REFLET_FMTS_DIR fmts fmts)

# Resolve pure single-source-of-truth `reflet_kits/ota/ota_wire.h` without requiring Reflet::Base.
set(_reflet_ota_include_dir "")
if(NOT "${REFLET_OTA_DIR}" STREQUAL "")
  if(EXISTS "${REFLET_OTA_DIR}/reflet_kits/ota/ota_wire.h")
    set(_reflet_ota_include_dir "${REFLET_OTA_DIR}")
  else()
    message(FATAL_ERROR "REFLET_OTA_DIR was explicitly set to '${REFLET_OTA_DIR}', missing reflet_kits/ota/ota_wire.h.")
  endif()
elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/reflet-ota/reflet_kits/ota/ota_wire.h")
  set(_reflet_ota_include_dir "${CMAKE_CURRENT_SOURCE_DIR}/third_party/reflet-ota")
elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../reflet-ota/reflet_kits/ota/ota_wire.h")
  set(_reflet_ota_include_dir "${CMAKE_CURRENT_SOURCE_DIR}/../reflet-ota")
else()
  find_package(RefletKitOta CONFIG QUIET)
  if(TARGET Reflet::Kit::OtaWire)
    set(_reflet_ota_include_dir "")
  elseif(NOT REFLET_OFFLINE)
    FetchContent_Declare(
      reflet_ota_wire
      GIT_REPOSITORY "https://github.com/${REFLET_GIT_ORG}/reflet-ota.git"
      GIT_TAG main
      GIT_SHALLOW TRUE
    )
    FetchContent_Populate(reflet_ota_wire)
    set(_reflet_ota_include_dir "${reflet_ota_wire_SOURCE_DIR}")
  else()
    message(FATAL_ERROR "Dependency 'reflet-ota' (ota_wire.h) not found locally and REFLET_OFFLINE=ON.")
  endif()
endif()

# Embed all `.inja` templates into a single header using pure CMake (zero Python).
file(GLOB_RECURSE REFLET_CLI_TEMPLATE_FILES CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/templates/*.inja"
)
set(_REFLET_EMBEDDED_TEMPLATES_HEADER "${CMAKE_BINARY_DIR}/generated/embedded_templates.h")
add_custom_command(
  OUTPUT "${_REFLET_EMBEDDED_TEMPLATES_HEADER}"
  COMMAND "${CMAKE_COMMAND}"
    "-DTEMPLATES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/templates"
    "-DOUTPUT_FILE=${_REFLET_EMBEDDED_TEMPLATES_HEADER}"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedTemplates.cmake"
  DEPENDS ${REFLET_CLI_TEMPLATE_FILES} "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedTemplates.cmake"
  COMMENT "Embedding Reflet CLI templates"
  VERBATIM
)

# Reusable static library containing all CLI base/ota/platform/github/assets/commands logic
add_library(reflet_cli_base STATIC
  "${_REFLET_EMBEDDED_TEMPLATES_HEADER}"
  src/base/cli_context.cpp
  src/base/hex.cpp
  src/ota/patch_format.cpp
  src/platform/http_server.cpp
  src/platform/paths.cpp
  src/platform/process.cpp
  src/platform/terminal.cpp
  src/templates/scaffold_guard.cpp
  src/templates/template_engine.cpp
  src/github/auth.cpp
  src/github/kit_manifest.cpp
  src/github/publish_client.cpp
  src/github/registry.cpp
  src/github/toolchain_versions.cpp
  src/github/upstream.cpp
  src/assets/fmts_baker.cpp
  src/assets/font_registry.cpp
  src/assets/icon_generator.cpp
  src/assets/icon_scanner.cpp
  src/assets/subsetter.cpp
  src/commands/project/create_command.cpp
  src/commands/project/config_command.cpp
  src/commands/project/platform_command.cpp
  src/commands/project/platform_scaffold.cpp
  src/commands/build/build_command.cpp
  src/commands/build/dev_command.cpp
  src/commands/build/package_command.cpp
  src/commands/build/release_command.cpp
  src/commands/assets/assets_command.cpp
  src/commands/assets/font_command.cpp
  src/commands/ota/pack_command.cpp
  src/commands/ota/patch_command.cpp
  src/commands/ota/diff_command.cpp
  src/commands/registry/kit_command.cpp
  src/commands/env/doctor_command.cpp
  src/commands/env/setup_command.cpp
)

# Vendored cross-platform standard OS directories library (sago007/PlatformFolders, MIT).
add_library(reflet_platform_folders STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/third_party/platform_folders/sago/platform_folders.cpp"
)
target_include_directories(reflet_platform_folders SYSTEM PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/third_party/platform_folders"
)
if(WIN32)
  target_link_libraries(reflet_platform_folders PUBLIC shell32 ole32)
endif()

target_link_libraries(reflet_cli_base
  PUBLIC
    reflet_tool_core
    fpak::fpak
    fmts::fmts
  PRIVATE
    reflet_platform_folders
)

if(TARGET Reflet::Kit::OtaWire)
  target_link_libraries(reflet_cli_base PUBLIC Reflet::Kit::OtaWire)
endif()

if(NOT "${_reflet_ota_include_dir}" STREQUAL "")
  target_include_directories(reflet_cli_base PUBLIC "${_reflet_ota_include_dir}")
endif()

if(WIN32)
  target_link_libraries(reflet_cli_base PUBLIC bcrypt ws2_32)
endif()

target_include_directories(reflet_cli_base
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  PRIVATE
    "${CMAKE_BINARY_DIR}/generated"
)

# Treat vendored third-party headers as SYSTEM to keep project warnings strict & clean.
target_include_directories(reflet_cli_base SYSTEM
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/nlohmann_json/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/tomlplusplus/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/cli11/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/inja/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/stb"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/platform_folders"
)

if(MSVC)
  target_compile_options(reflet_cli_base PUBLIC /W4 /EHsc /utf-8)
  target_compile_definitions(reflet_cli_base PUBLIC _CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
else()
  target_compile_options(reflet_cli_base PUBLIC -Wall -Wextra -Wpedantic)
endif()

# Standalone `reflet` CLI executable
add_executable(reflet src/main.cpp)
target_link_libraries(reflet PRIVATE reflet_cli_base)

if(MSVC)
  target_compile_options(reflet PRIVATE /W4 /EHsc /utf-8)
else()
  target_compile_options(reflet PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(REFLET_CLI_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
