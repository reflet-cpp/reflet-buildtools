#pragma once

/// @file patch_format.h
/// @brief Reflet/OTA `.rpatch` helpers consuming single-source-of-truth `reflet_kits/ota/ota_wire.h` and pure `fpak`.

#include <reflet_kits/ota/ota_wire.h>
#include <cstddef>
#include <cstdint>
#include <fpak/builder.hpp>
#include <fpak/ed25519.hpp>
#include <fpak/fpak.hpp>
#include <fpak/hash.hpp>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace reflet::cli {

  using reflet::ota_wire::hasCapability;
  using reflet::ota_wire::kOtaContractEntryId;
  using reflet::ota_wire::kPatchMetaEntryId;
  using reflet::ota_wire::OtaCapabilities;
  using reflet::ota_wire::OtaContractDescriptor;
  using reflet::ota_wire::platformAllowsNativeCodePatch;
  using reflet::ota_wire::RefletPatchKind;
  using reflet::ota_wire::RefletPatchMeta;
  using reflet::ota_wire::RefletPatchTargetPlatform;

  /// @brief Reflet semantic entry kind tags stored inside `fpak::Entry::kind`.
  enum class RefletEntryKind : uint8_t {
    Asset = 0,
    Shader = 1,
    ComputeShader = 2,
    FontFmts = 3,
    PipelineBlob = 4,
  };

  inline constexpr uint64_t kOtaDesignEntryId = fpak::fnv1a64("__reflet_ota_design");
  inline constexpr uint64_t kOtaUiEntryId = fpak::fnv1a64("__reflet_ota_ui");
  inline constexpr uint64_t kOtaModuleEntryId = fpak::fnv1a64("__reflet_ota_module");

  [[nodiscard]] bool isReservedOtaEntryId(uint64_t id) noexcept;

  /// @brief Embeds `meta` and `contract` into `builder` and serializes a SHA-256 / HMAC-SHA256 `.rpatch` archive.
  [[nodiscard]] std::vector<uint8_t> buildRpatch(fpak::Builder& builder,
                                                 const RefletPatchMeta& meta,
                                                 const OtaContractDescriptor& contract,
                                                 std::span<const uint8_t> hmac_key = {});

  /// @brief Embeds `meta` and `contract` into `builder` and serializes an Ed25519-signed `.rpatch` archive.
  [[nodiscard]] std::vector<uint8_t> buildRpatchEd25519(fpak::Builder& builder,
                                                        const RefletPatchMeta& meta,
                                                        const OtaContractDescriptor& contract,
                                                        std::span<const uint8_t, fpak::ed25519::kSeedSize> seed);

  [[nodiscard]] std::optional<RefletPatchMeta> extractPatchMeta(const fpak::View& patch) noexcept;
  [[nodiscard]] std::optional<OtaContractDescriptor> extractOtaContract(const fpak::View& patch) noexcept;

  [[nodiscard]] const char* fpakStatusString(fpak::Status status) noexcept;
  [[nodiscard]] const char* entryKindName(uint8_t kind) noexcept;
  [[nodiscard]] const char* patchPlatformName(RefletPatchTargetPlatform p) noexcept;
  [[nodiscard]] std::string formatFpakFlags(uint16_t flags);
  [[nodiscard]] std::string formatOtaCapabilities(uint32_t mask);

}  // namespace reflet::cli
