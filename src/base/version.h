#pragma once

/// @file version.h
/// @brief Version metadata for the standalone Reflet CLI.

#include <string_view>

namespace reflet::cli {

  inline constexpr std::string_view kCliVersion = "1.0.0";
  inline constexpr std::string_view kCliName = "reflet";

}  // namespace reflet::cli
