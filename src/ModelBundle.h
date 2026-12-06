#pragma once

#include "AssetPack.h"
#include "Character.h"

namespace keshin2d {

struct AssetBytes {
  const uint8_t* data = nullptr;
  size_t size = 0;
};

struct ModelAssets {
  size_t featureBytes = 0;
  AssetBytes model, hands, faces;
};

class ModelBundle {
public:
  bool begin(const uint8_t* data, size_t size) {
    constexpr size_t table = 8 + kModelCount * kEntryBytes;
    if (size < table || std::memcmp(data, "K2M1", 4) || read32(data + 4) != kModelCount)
      return false;
    size_t next = table;
    for (unsigned i = 0; i < kModelCount; ++i) {
      const auto* entry = data + 8 + i * kEntryBytes;
      const size_t features = read32(entry);
      if (!features || features > 512 * 1024 || (features & 1)) return false;
      for (unsigned part = 0; part < 3; ++part) {
        const size_t offset = read32(entry + 4 + part * 8);
        const size_t length = read32(entry + 8 + part * 8);
        if (offset != next || length > size - next || (part < 2 && !length))
          return false;
        next += length;
      }
      models_[i] = {features, bytes(data, entry + 4), bytes(data, entry + 12), bytes(data, entry + 20)};
    }
    return next == size;
  }

  const ModelAssets& model(Character character, bool alternate = false) const {
    return models_[unsigned(character) * 2 + unsigned(alternate)];
  }

private:
  static constexpr size_t kEntryBytes = 28;
  static constexpr unsigned kModelCount = 2 * kCharacterCount;
  ModelAssets models_[kModelCount]{};

  static AssetBytes bytes(const uint8_t* data, const uint8_t* pair) {
    const size_t size = read32(pair + 4);
    return {size ? data + read32(pair) : nullptr, size};
  }
};

}  // namespace keshin2d
