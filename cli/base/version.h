#pragma once

/// @file version.h
/// @brief Version metadata for `reflet` CLI and `refletc` compiler.

#include <string_view>

namespace reflet::cli {

  inline constexpr std::string_view kCliVersion = "1.0.2";
  inline constexpr std::string_view kCliName = "reflet";
  inline constexpr std::string_view kCompilerName = "refletc";

}  // namespace reflet::cli
