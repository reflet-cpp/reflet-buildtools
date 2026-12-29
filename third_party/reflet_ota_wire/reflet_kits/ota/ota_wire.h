#pragma once

/// @file ota_wire.h
/// @brief Shared binary wire contract for `Reflet::Kit::Ota` and `reflet-cli`.
/// Depends only on `<fpak/hash.hpp>` and standard C++20/23/26 headers (zero `Reflet::Base` dependency).

#include <fpak/hash.hpp>

#include <cstddef>
#include <cstdint>

namespace reflet::ota_wire {

  /// @brief Target operating system / runtime platform encoded in `RefletPatchMeta`.
  enum class RefletPatchTargetPlatform : uint8_t {
    Any = 0,
    Linux = 1,
    Windows = 2,
    Android = 3,
    MacOS = 4,
    Wasm = 5,
  };

  /// @brief Payload class carried by a `.rpatch` overlay bundle.
  enum class RefletPatchKind : uint8_t {
    AssetsAndShaders = 0,
    NativeModule = 1,
  };

  /// @brief Returns the `RefletPatchTargetPlatform` matching the current compilation target.
  [[nodiscard]] constexpr RefletPatchTargetPlatform currentPatchPlatform() noexcept {
#if defined(__ANDROID__)
    return RefletPatchTargetPlatform::Android;
#elif defined(_WIN32)
    return RefletPatchTargetPlatform::Windows;
#elif defined(__EMSCRIPTEN__) || defined(__wasm__)
    return RefletPatchTargetPlatform::Wasm;
#elif defined(__APPLE__)
    return RefletPatchTargetPlatform::MacOS;
#elif defined(__linux__)
    return RefletPatchTargetPlatform::Linux;
#else
    return RefletPatchTargetPlatform::Any;
#endif
  }

  /// @brief Returns true only for platforms permitting dynamic native-code OTA patches.
  /// Android, Wasm, macOS, and wildcard `Any` are blocked for W^X and store-policy compliance.
  [[nodiscard]] constexpr bool platformAllowsNativeCodePatch(RefletPatchTargetPlatform p) noexcept {
    return p == RefletPatchTargetPlatform::Linux || p == RefletPatchTargetPlatform::Windows;
  }

  /// @brief Reserved TOC identifier storing the 64-byte `RefletPatchMeta` record inside `.rpatch`.
  inline constexpr uint64_t kPatchMetaEntryId = ::fpak::fnv1a64("__reflet_patch_meta");

  /// @brief 64-byte little-endian POD metadata stored under `kPatchMetaEntryId` in a `.rpatch` bundle.
  struct alignas(8) RefletPatchMeta {
    static constexpr uint32_t kMagic = 0x54415052u;  // "RPAT" little-endian
    static constexpr uint16_t kFormatVersion = 1u;
    static constexpr uint8_t kEntryFlagTombstone = 1u << 0;

    uint32_t magic{kMagic};
    uint16_t format_version{kFormatVersion};
    uint8_t target_platform{0};
    uint8_t patch_kind{0};
    uint32_t patch_number{0};
    uint32_t min_engine_abi{1};
    uint64_t created_utc{0};
    uint8_t base_release_sha256[32]{};
    uint8_t reserved[8]{};
  };
  static_assert(sizeof(RefletPatchMeta) == 64);
  static_assert(offsetof(RefletPatchMeta, magic) == 0);
  static_assert(offsetof(RefletPatchMeta, format_version) == 4);
  static_assert(offsetof(RefletPatchMeta, target_platform) == 6);
  static_assert(offsetof(RefletPatchMeta, patch_kind) == 7);
  static_assert(offsetof(RefletPatchMeta, patch_number) == 8);
  static_assert(offsetof(RefletPatchMeta, min_engine_abi) == 12);
  static_assert(offsetof(RefletPatchMeta, created_utc) == 16);
  static_assert(offsetof(RefletPatchMeta, base_release_sha256) == 24);
  static_assert(offsetof(RefletPatchMeta, reserved) == 56);

  /// @brief Bitmask of capabilities requested by a patch or permitted by the host runtime.
  enum class OtaCapabilities : uint32_t {
    None = 0u,
    Assets = 1u << 0,
    Shaders = 1u << 1,
    Fonts = 1u << 2,
    DesignTokens = 1u << 3,
    DeclarativeUi = 1u << 4,
    NativeCode = 1u << 5,
    AllSafe = Assets | Shaders | Fonts | DesignTokens | DeclarativeUi,
  };

  /// @brief Bitwise OR operator for `OtaCapabilities`.
  [[nodiscard]] constexpr OtaCapabilities operator|(OtaCapabilities a, OtaCapabilities b) noexcept {
    return static_cast<OtaCapabilities>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
  }

  /// @brief Bitwise AND operator for `OtaCapabilities`.
  [[nodiscard]] constexpr OtaCapabilities operator&(OtaCapabilities a, OtaCapabilities b) noexcept {
    return static_cast<OtaCapabilities>(static_cast<uint32_t>(a) & static_cast<uint32_t>(b));
  }

  /// @brief Compound bitwise OR operator for `OtaCapabilities`.
  constexpr OtaCapabilities& operator|=(OtaCapabilities& a, OtaCapabilities b) noexcept {
    a = a | b;
    return a;
  }

  /// @brief Returns true when @p cap bits are all set in @p mask.
  [[nodiscard]] constexpr bool hasCapability(uint32_t mask, OtaCapabilities cap) noexcept {
    const uint32_t bits = static_cast<uint32_t>(cap);
    return (mask & bits) == bits;
  }

  /// @brief Returns true when @p cap bits are all set in @p mask.
  [[nodiscard]] constexpr bool hasCapability(OtaCapabilities mask, OtaCapabilities cap) noexcept {
    return hasCapability(static_cast<uint32_t>(mask), cap);
  }

  /// @brief Reserved TOC identifier for the 96-byte `OtaContractDescriptor` inside `.rpatch`.
  inline constexpr uint64_t kOtaContractEntryId = ::fpak::fnv1a64("__reflet_ota_contract");

  /// @brief Reserved TOC identifier for the JSON arbitrary file patch manifest inside `.fpatch`/`.fpak`.
  inline constexpr uint64_t kFilePatchManifestEntryId = ::fpak::fnv1a64("__reflet_file_patch_manifest");

  /// @brief Fixed 96-byte little-endian POD contract descriptor stored inside an OTA patch.
  struct alignas(8) OtaContractDescriptor {
    static constexpr uint32_t kMagic = 0x43544F52u;  // "ROTC" little-endian
    static constexpr uint16_t kVersion = 1u;

    uint32_t magic{kMagic};
    uint16_t version{kVersion};
    uint16_t reserved0{0};
    uint32_t engine_abi{1};
    uint32_t kit_abi{1};
    uint64_t design_schema_hash{0};
    uint64_t ui_schema_hash{0};
    uint64_t host_api_table_hash{0};
    uint32_t capabilities_mask{0};
    uint16_t min_host_semver[3]{0, 0, 0};
    uint16_t max_host_semver[3]{0xFFFFu, 0xFFFFu, 0xFFFFu};
    uint8_t base_release_sha256[32]{};
    uint64_t channel_hash{0};
  };
  static_assert(sizeof(OtaContractDescriptor) == 96);
  static_assert(offsetof(OtaContractDescriptor, magic) == 0);
  static_assert(offsetof(OtaContractDescriptor, version) == 4);
  static_assert(offsetof(OtaContractDescriptor, reserved0) == 6);
  static_assert(offsetof(OtaContractDescriptor, engine_abi) == 8);
  static_assert(offsetof(OtaContractDescriptor, kit_abi) == 12);
  static_assert(offsetof(OtaContractDescriptor, design_schema_hash) == 16);
  static_assert(offsetof(OtaContractDescriptor, ui_schema_hash) == 24);
  static_assert(offsetof(OtaContractDescriptor, host_api_table_hash) == 32);
  static_assert(offsetof(OtaContractDescriptor, capabilities_mask) == 40);
  static_assert(offsetof(OtaContractDescriptor, min_host_semver) == 44);
  static_assert(offsetof(OtaContractDescriptor, max_host_semver) == 50);
  static_assert(offsetof(OtaContractDescriptor, base_release_sha256) == 56);
  static_assert(offsetof(OtaContractDescriptor, channel_hash) == 88);

}  // namespace reflet::ota_wire
