include(FetchContent)
include(GoogleTest)

function(_reflet_cli_resolve_gtest)
  if(TARGET GTest::gtest_main)
    return()
  endif()

  find_package(GTest CONFIG QUIET)
  if(TARGET GTest::gtest_main)
    return()
  endif()

  set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
  set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
  set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)

  # Sibling forma checkout
  set(_sibling_gtest "${CMAKE_CURRENT_SOURCE_DIR}/../../forma/third_party/googletest")
  if(EXISTS "${_sibling_gtest}/CMakeLists.txt")
    add_subdirectory("${_sibling_gtest}" "${CMAKE_BINARY_DIR}/_deps/googletest" EXCLUDE_FROM_ALL)
    return()
  endif()

  # Shared OS cache: $ENV{REFLET_CACHE_DIR}/deps/googletest-v1.17.0
  set(_cache_root "")
  if(DEFINED ENV{REFLET_CACHE_DIR} AND NOT "$ENV{REFLET_CACHE_DIR}" STREQUAL "")
    set(_cache_root "$ENV{REFLET_CACHE_DIR}")
  elseif(WIN32 AND DEFINED ENV{LOCALAPPDATA} AND NOT "$ENV{LOCALAPPDATA}" STREQUAL "")
    set(_cache_root "$ENV{LOCALAPPDATA}/reflet")
  elseif(APPLE AND DEFINED ENV{HOME} AND NOT "$ENV{HOME}" STREQUAL "")
    set(_cache_root "$ENV{HOME}/Library/Caches/reflet")
  elseif(DEFINED ENV{HOME} AND NOT "$ENV{HOME}" STREQUAL "")
    set(_cache_root "$ENV{HOME}/.cache/reflet")
  endif()

  if(NOT "${_cache_root}" STREQUAL "")
    set(_cached_gtest "${_cache_root}/deps/googletest-v1.17.0")
    if(EXISTS "${_cached_gtest}/CMakeLists.txt")
      add_subdirectory("${_cached_gtest}" "${CMAKE_BINARY_DIR}/_deps/googletest" EXCLUDE_FROM_ALL)
      return()
    endif()
  endif()

  if(REFLET_OFFLINE)
    message(FATAL_ERROR "GTest::gtest_main not found locally and REFLET_OFFLINE=ON.")
  endif()

  FetchContent_Declare(
    googletest
    GIT_REPOSITORY "https://github.com/google/googletest.git"
    GIT_TAG v1.17.0
    GIT_SHALLOW TRUE
  )
  FetchContent_MakeAvailable(googletest)
endfunction()

_reflet_cli_resolve_gtest()

add_executable(refletc_tests
  compiler/shader/test_sha256.cpp
  compiler/shader/test_shader_parser.cpp
  compiler/shader/test_shader_lower_and_codegen.cpp
  compiler/shader/test_shader_cache_compiler.cpp
  compiler/shader/test_shader_batch_builder.cpp
  compiler/embed/test_embed_resources_fonts_images.cpp
  compiler/font/test_fmts_baker.cpp
  compiler/pack/test_fpak_packer.cpp
  compiler/util/test_schemas.cpp
)
target_include_directories(refletc_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(refletc_tests PRIVATE refletc_base GTest::gtest_main)
target_compile_definitions(refletc_tests PRIVATE
  REFLETC_BIN_PATH="$<TARGET_FILE:refletc>"
)

if(MSVC)
  target_compile_options(refletc_tests PRIVATE /W4 /EHsc /utf-8)
else()
  target_compile_options(refletc_tests PRIVATE -Wall -Wextra -Wpedantic)
endif()

gtest_discover_tests(refletc_tests
  PROPERTIES
    TIMEOUT 60
)

if(REFLET_BUILD_COMPILER_ONLY)
  return()
endif()

add_executable(reflet_cli_tests
  cli/ota/test_crypto_and_fpak.cpp
  cli/ota/test_patch_and_diff.cpp
  cli/assets/test_fonts.cpp
  cli/assets/test_icons.cpp
  cli/commands/test_project_and_scaffold.cpp
  cli/commands/test_migration_deps_hermetic.cpp
  cli/commands/test_build_dev_package.cpp
  cli/commands/test_cli_smoke.cpp
  cli/github/test_registry_and_kits.cpp
  cli/platform/test_http_server_and_paths.cpp
)
target_include_directories(reflet_cli_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(reflet_cli_tests PRIVATE reflet_cli_base GTest::gtest_main)
target_compile_definitions(reflet_cli_tests PRIVATE
  REFLET_CLI_BIN_PATH="$<TARGET_FILE:reflet>"
)

if(MSVC)
  target_compile_options(reflet_cli_tests PRIVATE /W4 /EHsc /utf-8)
else()
  target_compile_options(reflet_cli_tests PRIVATE -Wall -Wextra -Wpedantic)
endif()

gtest_discover_tests(reflet_cli_tests
  WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
  PROPERTIES
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    TIMEOUT 120
)
