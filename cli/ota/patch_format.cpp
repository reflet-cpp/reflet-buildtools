#include "cli/ota/patch_format.h"

#include <cstring>

namespace reflet::cli {

  bool isReservedOtaEntryId(uint64_t id) noexcept {
    return id == kPatchMetaEntryId || id == kOtaContractEntryId || id == kOtaDesignEntryId || id == kOtaUiEntryId ||
           id == kOtaModuleEntryId;
  }

  std::vector<uint8_t> buildRpatch(fpak::Builder& builder,
                                   const RefletPatchMeta& meta,
                                   const OtaContractDescriptor& contract,
                                   std::span<const uint8_t> hmac_key) {
    builder.add(kPatchMetaEntryId, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&meta), sizeof(meta)),
                static_cast<uint8_t>(RefletEntryKind::Asset), fpak::entry_flags::kNone);
    builder.add(kOtaContractEntryId,
                std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&contract), sizeof(contract)),
                static_cast<uint8_t>(RefletEntryKind::Asset), fpak::entry_flags::kNone);

    const uint16_t hdr_flags = hmac_key.empty() ? fpak::flags::kHasSha256 : fpak::flags::kHasHmacSha256;
    return builder.build(hdr_flags, hmac_key);
  }

  std::vector<uint8_t> buildRpatchEd25519(fpak::Builder& builder,
                                          const RefletPatchMeta& meta,
                                          const OtaContractDescriptor& contract,
                                          std::span<const uint8_t, fpak::ed25519::kSeedSize> seed) {
    builder.add(kPatchMetaEntryId, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&meta), sizeof(meta)),
                static_cast<uint8_t>(RefletEntryKind::Asset), fpak::entry_flags::kNone);
    builder.add(kOtaContractEntryId,
                std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&contract), sizeof(contract)),
                static_cast<uint8_t>(RefletEntryKind::Asset), fpak::entry_flags::kNone);
    return builder.buildEd25519(seed);
  }

  std::optional<RefletPatchMeta> extractPatchMeta(const fpak::View& patch) noexcept {
    if (!patch.isValid()) {
      return std::nullopt;
    }
    fpak::Status st = fpak::Status::Ok;
    const auto payload = patch.findPayload(kPatchMetaEntryId, &st);
    if (!payload.has_value() || payload->size() != sizeof(RefletPatchMeta)) {
      return std::nullopt;
    }
    RefletPatchMeta meta{};
    std::memcpy(&meta, payload->data(), sizeof(RefletPatchMeta));
    if (meta.magic != RefletPatchMeta::kMagic || meta.format_version != RefletPatchMeta::kFormatVersion) {
      return std::nullopt;
    }
    if (meta.target_platform > static_cast<uint8_t>(RefletPatchTargetPlatform::Wasm) ||
        meta.patch_kind > static_cast<uint8_t>(RefletPatchKind::NativeModule)) {
      return std::nullopt;
    }
    return meta;
  }

  std::optional<OtaContractDescriptor> extractOtaContract(const fpak::View& patch) noexcept {
    if (!patch.isValid()) {
      return std::nullopt;
    }
    fpak::Status st = fpak::Status::Ok;
    const auto payload = patch.findPayload(kOtaContractEntryId, &st);
    if (!payload.has_value() || payload->size() != sizeof(OtaContractDescriptor)) {
      return std::nullopt;
    }
    OtaContractDescriptor contract{};
    std::memcpy(&contract, payload->data(), sizeof(OtaContractDescriptor));
    if (contract.magic != OtaContractDescriptor::kMagic || contract.version != OtaContractDescriptor::kVersion) {
      return std::nullopt;
    }
    return contract;
  }

  const char* fpakStatusString(fpak::Status status) noexcept {
    switch (status) {
      case fpak::Status::Ok:
        return "ok";
      case fpak::Status::InvalidHeader:
        return "invalid header";
      case fpak::Status::InvalidBounds:
        return "corrupt bounds or unsorted TOC";
      case fpak::Status::InvalidDigest:
        return "digest mismatch";
      case fpak::Status::MissingKey:
        return "missing key (HMAC or Ed25519 pubkey required)";
      case fpak::Status::NotFound:
        return "entry not found";
      case fpak::Status::CrcMismatch:
        return "entry CRC-32 mismatch";
      case fpak::Status::Tombstoned:
        return "entry tombstoned";
    }
    return "unknown error";
  }

  const char* entryKindName(uint8_t kind) noexcept {
    switch (static_cast<RefletEntryKind>(kind)) {
      case RefletEntryKind::Asset:
        return "asset";
      case RefletEntryKind::Shader:
        return "shader";
      case RefletEntryKind::ComputeShader:
        return "compute_shader";
      case RefletEntryKind::FontFmts:
        return "font";
      case RefletEntryKind::PipelineBlob:
        return "pipeline";
    }
    return "unknown";
  }

  const char* patchPlatformName(RefletPatchTargetPlatform p) noexcept {
    switch (p) {
      case RefletPatchTargetPlatform::Any:
        return "any";
      case RefletPatchTargetPlatform::Linux:
        return "linux";
      case RefletPatchTargetPlatform::Windows:
        return "windows";
      case RefletPatchTargetPlatform::Android:
        return "android";
      case RefletPatchTargetPlatform::MacOS:
        return "macos";
      case RefletPatchTargetPlatform::Wasm:
        return "wasm";
    }
    return "unknown";
  }

  std::string formatFpakFlags(uint16_t flags) {
    std::string out;
    auto append = [&](const char* name) {
      if (!out.empty()) {
        out += ", ";
      }
      out += name;
    };
    if ((flags & fpak::flags::kHasSha256) != 0u) {
      append("SHA-256");
    }
    if ((flags & fpak::flags::kHasHmacSha256) != 0u) {
      append("HMAC-SHA256");
    }
    if ((flags & fpak::flags::kHasEd25519) != 0u) {
      append("Ed25519");
    }
    if ((flags & fpak::flags::kStaticRoData) != 0u) {
      append("STATIC_RODATA");
    }
    return out.empty() ? "NONE" : out;
  }

  std::string formatOtaCapabilities(uint32_t mask) {
    std::string out;
    auto append = [&](OtaCapabilities cap, const char* name) {
      if (hasCapability(mask, cap)) {
        if (!out.empty()) {
          out += "|";
        }
        out += name;
      }
    };
    append(OtaCapabilities::Assets, "Assets");
    append(OtaCapabilities::Shaders, "Shaders");
    append(OtaCapabilities::Fonts, "Fonts");
    append(OtaCapabilities::DesignTokens, "DesignTokens");
    append(OtaCapabilities::DeclarativeUi, "DeclarativeUi");
    append(OtaCapabilities::NativeCode, "NativeCode");
    return out.empty() ? "None" : out;
  }

}  // namespace reflet::cli
