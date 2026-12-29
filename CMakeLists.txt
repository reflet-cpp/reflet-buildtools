cmake_minimum_required(VERSION 3.25)
project(reflet-buildtools VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(FetchContent)

option(REFLET_BUILD_COMPILER_ONLY "Build only the standalone refletc build-time compiler" OFF)
option(REFLET_STATIC_FPAK_DEPS "Force fpak to build and statically link bundled aws-lc, xz, and zstd" OFF)
option(REFLET_CLI_BUILD_TESTS "Build standalone CTest suite for reflet-buildtools (refletc and reflet)" ON)
option(REFLET_OFFLINE "Disable FetchContent network downloads" OFF)
set(REFLET_GIT_ORG "reflet-cpp" CACHE STRING "GitHub organization for Reflet repositories")

set(REFLET_FPAK_DIR "" CACHE PATH "Explicit path to standalone fpak repository")
set(REFLET_FMTS_DIR "" CACHE PATH "Explicit path to standalone fmts repository")
set(REFLET_OTA_DIR "" CACHE PATH "Explicit path to standalone reflet-ota repository")

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

if(REFLET_OFFLINE AND NOT REFLET_STATIC_FPAK_DEPS)
  set(FPAK_ALLOW_FETCHCONTENT OFF CACHE BOOL "" FORCE)
endif()

# When building portable release binaries, force fpak to compile and statically
# link bundled aws-lc, xz, and zstd instead of host OpenSSL/liblzma/libzstd.
if(REFLET_STATIC_FPAK_DEPS)
  set(CMAKE_DISABLE_FIND_PACKAGE_OpenSSL ON CACHE BOOL "" FORCE)
  set(CMAKE_DISABLE_FIND_PACKAGE_LibLZMA ON CACHE BOOL "" FORCE)
  set(CMAKE_DISABLE_FIND_PACKAGE_zstd ON CACHE BOOL "" FORCE)
  set(CMAKE_DISABLE_FIND_PACKAGE_PkgConfig ON CACHE BOOL "" FORCE)
  set(FPAK_ALLOW_FETCHCONTENT ON CACHE BOOL "" FORCE)
  set(FPAK_BUILD_TESTS OFF CACHE BOOL "" FORCE)
endif()

# 4-tier zero-conflict dependency cascade:
#   explicit override -> in-tree submodule (third_party/<name>) -> sibling (../<name>)
#   -> find_package(<pkg> CONFIG QUIET) -> FetchContent (when NOT REFLET_OFFLINE)
function(_reflet_cli_resolve_dep dep_name target_alias explicit_var pkg_name repo_name git_org)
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
    GIT_REPOSITORY "https://github.com/${git_org}/${repo_name}.git"
    GIT_TAG main
    GIT_SHALLOW TRUE
  )
  FetchContent_MakeAvailable(${dep_name})
endfunction()

_reflet_cli_resolve_dep(fpak fpak::fpak REFLET_FPAK_DIR fpak fpak WeekAhrin)
_reflet_cli_resolve_dep(fmts fmts::fmts REFLET_FMTS_DIR fmts fmts WeekAhrin)

# Embed compiler `.inja` templates for `refletc` (zero Python).
file(GLOB_RECURSE REFLETC_TEMPLATE_FILES CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/resources/templates/compiler/*.inja"
)
set(_REFLETC_EMBEDDED_TEMPLATES_HEADER "${CMAKE_BINARY_DIR}/generated/embedded_compiler_templates.h")
add_custom_command(
  OUTPUT "${_REFLETC_EMBEDDED_TEMPLATES_HEADER}"
  COMMAND "${CMAKE_COMMAND}"
    "-DTEMPLATES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/resources/templates/compiler"
    "-DOUTPUT_FILE=${_REFLETC_EMBEDDED_TEMPLATES_HEADER}"
    "-DNAMESPACE=reflet::compiler::embedded_templates"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedTemplates.cmake"
  DEPENDS ${REFLETC_TEMPLATE_FILES} "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedTemplates.cmake"
  COMMENT "Embedding refletc compiler templates"
  VERBATIM
)

# Embed JSON Schemas and canonical schema constants for `refletc` and `reflet` (zero Python).
file(GLOB REFLET_SCHEMA_FILES CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/schemas/*.schema.json"
)
set(_REFLET_EMBEDDED_SCHEMAS_HEADER "${CMAKE_BINARY_DIR}/generated/embedded_schemas.h")
add_custom_command(
  OUTPUT "${_REFLET_EMBEDDED_SCHEMAS_HEADER}"
  COMMAND "${CMAKE_COMMAND}"
    "-DSCHEMAS_DIR=${CMAKE_CURRENT_SOURCE_DIR}/schemas"
    "-DOUTPUT_FILE=${_REFLET_EMBEDDED_SCHEMAS_HEADER}"
    "-DNAMESPACE=reflet::compiler::embedded_schemas"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedSchemas.cmake"
  DEPENDS ${REFLET_SCHEMA_FILES} "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedSchemas.cmake"
  COMMENT "Embedding Reflet JSON schemas"
  VERBATIM
)

# ==============================================================================
# refletc — unified build-time compiler (shader, embed, font bake-fmts, pack)
# ==============================================================================
add_library(refletc_base STATIC
  "${_REFLETC_EMBEDDED_TEMPLATES_HEADER}"
  "${_REFLET_EMBEDDED_SCHEMAS_HEADER}"
  compiler/driver/compiler_cli.cpp
  compiler/driver/process_runner.cpp
  compiler/util/fs_util.cpp
  compiler/util/hex.cpp
  compiler/util/schema_registry.cpp
  compiler/util/sha256.cpp
  compiler/util/template_render.cpp
  compiler/shader/shader_block_parser.cpp
  compiler/shader/shader_lowerer.cpp
  compiler/shader/shader_codegen.cpp
  compiler/shader/shader_cache_compiler.cpp
  compiler/shader/shader_batch_builder.cpp
  compiler/embed/stb_impl.cpp
  compiler/embed/file_embedder.cpp
  compiler/embed/font_embedder.cpp
  compiler/embed/image_dimensions.cpp
  compiler/embed/image_atlas_embedder.cpp
  compiler/font/fmts_baker.cpp
  compiler/pack/fpak_packer.cpp
)
target_include_directories(refletc_base
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
  PRIVATE
    "${CMAKE_BINARY_DIR}/generated"
)
target_include_directories(refletc_base SYSTEM
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/nlohmann_json/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/inja/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/stb"
)
target_link_libraries(refletc_base
  PUBLIC
    fpak::fpak
    fmts::fmts
)
if(WIN32)
  target_link_libraries(refletc_base PUBLIC bcrypt)
endif()
if(MSVC)
  target_compile_options(refletc_base PRIVATE /W4 /EHsc /utf-8 /Os /Gy)
  target_compile_definitions(refletc_base PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
else()
  target_compile_options(refletc_base PRIVATE -Wall -Wextra -Wpedantic -Os -ffunction-sections -fdata-sections)
endif()

add_executable(refletc compiler/main.cpp)
target_link_libraries(refletc PRIVATE refletc_base)
if(MSVC)
  target_compile_options(refletc PRIVATE /W4 /EHsc /utf-8 /Os /Gy)
  target_link_options(refletc PRIVATE /OPT:REF /OPT:ICF)
else()
  target_compile_options(refletc PRIVATE -Wall -Wextra -Wpedantic -Os -ffunction-sections -fdata-sections)
  if(APPLE)
    target_link_options(refletc PRIVATE -Wl,-dead_strip)
  else()
    target_link_options(refletc PRIVATE -Wl,--gc-sections)
  endif()
endif()

if(REFLET_BUILD_COMPILER_ONLY)
  if(REFLET_CLI_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
  endif()
  return()
endif()

# ==============================================================================
# reflet — developer CLI (reuses refletc_base with zero duplicated logic)
# ==============================================================================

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
  "${CMAKE_CURRENT_SOURCE_DIR}/resources/templates/*.inja"
)
set(_REFLET_EMBEDDED_TEMPLATES_HEADER "${CMAKE_BINARY_DIR}/generated/embedded_templates.h")
add_custom_command(
  OUTPUT "${_REFLET_EMBEDDED_TEMPLATES_HEADER}"
  COMMAND "${CMAKE_COMMAND}"
    "-DTEMPLATES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/resources/templates"
    "-DOUTPUT_FILE=${_REFLET_EMBEDDED_TEMPLATES_HEADER}"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedTemplates.cmake"
  DEPENDS ${REFLET_CLI_TEMPLATE_FILES} "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedTemplates.cmake"
  COMMENT "Embedding Reflet CLI templates"
  VERBATIM
)

# Embed all default SVG icons into a single header using pure CMake (zero Python).
file(GLOB_RECURSE REFLET_CLI_ICON_FILES CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/resources/icons/*.svg"
)
set(_REFLET_EMBEDDED_ICONS_HEADER "${CMAKE_BINARY_DIR}/generated/embedded_icons.h")
add_custom_command(
  OUTPUT "${_REFLET_EMBEDDED_ICONS_HEADER}"
  COMMAND "${CMAKE_COMMAND}"
    "-DTEMPLATES_DIR=${CMAKE_CURRENT_SOURCE_DIR}/resources/icons"
    "-DOUTPUT_FILE=${_REFLET_EMBEDDED_ICONS_HEADER}"
    "-DNAMESPACE=reflet::cli::embedded_icons"
    "-DGLOB_PATTERN=*.svg"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedTemplates.cmake"
  DEPENDS ${REFLET_CLI_ICON_FILES} "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedTemplates.cmake"
  COMMENT "Embedding Reflet default SVG icons"
  VERBATIM
)

# Reusable static library containing all CLI modules
add_library(reflet_cli_base STATIC
  "${_REFLET_EMBEDDED_TEMPLATES_HEADER}"
  "${_REFLET_EMBEDDED_ICONS_HEADER}"
  cli/base/cli_context.cpp
  cli/ota/patch_format.cpp
  cli/platform/http_server.cpp
  cli/platform/paths.cpp
  cli/platform/process.cpp
  cli/platform/terminal.cpp
  cli/templates/scaffold_guard.cpp
  cli/templates/template_engine.cpp
  cli/github/auth/auth.cpp
  cli/github/registry/kit_manifest.cpp
  cli/github/registry/registry.cpp
  cli/github/release/publish_client.cpp
  cli/github/release/toolchain_versions.cpp
  cli/github/release/upstream.cpp
  cli/assets/fonts/font_registry.cpp
  cli/assets/fonts/subsetter.cpp
  cli/assets/icons/icon_generator.cpp
  cli/assets/icons/icon_scanner.cpp
  cli/commands/project/create_command.cpp
  cli/commands/project/config_command.cpp
  cli/commands/project/migrate_command.cpp
  cli/commands/project/upgrade_command.cpp
  cli/commands/project/platform_command.cpp
  cli/commands/project/platform_scaffold.cpp
  cli/config/lockfile.cpp
  cli/config/schema_migration.cpp
  cli/commands/build/build_command.cpp
  cli/commands/build/dev_command.cpp
  cli/commands/build/package_command.cpp
  cli/commands/build/release_command.cpp
  cli/commands/assets/assets_command.cpp
  cli/commands/assets/font_command.cpp
  cli/commands/ota/patch_command.cpp
  cli/commands/ota/diff_command.cpp
  cli/commands/registry/kit_command.cpp
  cli/commands/env/doctor_command.cpp
  cli/commands/env/schema_command.cpp
  cli/commands/env/setup_command.cpp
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
    refletc_base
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
    "${CMAKE_CURRENT_SOURCE_DIR}"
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
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/nanosvg"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/platform_folders"
)

if(MSVC)
  target_compile_options(reflet_cli_base PUBLIC /W4 /EHsc /utf-8)
  target_compile_definitions(reflet_cli_base PUBLIC _CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
else()
  target_compile_options(reflet_cli_base PUBLIC -Wall -Wextra -Wpedantic)
endif()

# Standalone `reflet` CLI executable
add_executable(reflet cli/main.cpp)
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
