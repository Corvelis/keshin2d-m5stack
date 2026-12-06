#pragma once

#include "AssetPack.h"
#include "Character.h"

namespace keshin2d {

enum WaveLayer : unsigned { SleeveBack, Palm, Cuff, PropCover, WaveLayerCount };

struct WaveTexture {
  int width = 0, height = 0;
  int x = 0, y = 0;
  const uint16_t* pixels = nullptr;
};

struct WaveHand {
  const uint32_t* palette = nullptr;
  unsigned elbowX = 0, elbowY = 0;  // Thousandths of the authored viewport.
  int wristX = 0, wristY = 0;         // Authored pixels from the elbow.
  WaveTexture layers[WaveLayerCount];
};

inline size_t waveDecodedBytes(const uint8_t* data, size_t size) {
  if (size <= 8 || std::memcmp(data, "K2W1", 4)) return 0;
  const auto bytes = read32(data + 4);
  return bytes <= 384 * 1024 ? bytes : 0;
}

class WavePack {
 public:
  bool begin(const uint8_t* data, size_t size) {
    count_ = 0;
    if (size < 4) return false;
    const unsigned count = read16(data + 2);
    constexpr size_t recordBytes = 8 + WaveLayerCount * 12;
    const size_t table = 4 + count * recordBytes;
    if (!count || count > kMaxHands || size < table) return false;
    const unsigned colors = read16(data);
    const size_t textures = table + colors * sizeof(uint32_t);
    if (!colors || textures > size || read32(data + table) != 0) return false;
    const auto* palette = reinterpret_cast<const uint32_t*>(data + table);
    for (unsigned i = 0; i < count; ++i) {
      const auto* record = data + 4 + i * recordBytes;
      auto& hand = hands_[i];
      hand = {};
      hand.elbowX = read16(record);
      hand.elbowY = read16(record + 2);
      if (hand.elbowX > 1000 || hand.elbowY > 1100) return false;
      hand.wristX = int16_t(read16(record + 4));
      hand.wristY = int16_t(read16(record + 6));
      for (unsigned part = 0; part < WaveLayerCount; ++part) {
        const auto* info = record + 8 + part * 12;
        const int w = read16(info), h = read16(info + 2);
        const size_t offset = read32(info + 8);
        if (!w && !h && !offset) continue;
        if (!w || !h || w > 320 || h > 336 || offset < textures || (offset & 1)
            || offset > size || size_t(w) * h * 2 > size - offset) return false;
        const auto* pixels = reinterpret_cast<const uint16_t*>(data + offset);
        if (std::any_of(pixels, pixels + w * h, [colors](auto color) { return color >= colors; })) return false;
        hand.layers[part] = {w, h, int16_t(read16(info + 4)), int16_t(read16(info + 6)), pixels};
        hand.palette = palette;
      }
    }
    count_ = count;
    return true;
  }

  const WaveHand* hand(Character character) const {
    return handAt(static_cast<unsigned>(character));
  }

  const WaveHand* handAt(unsigned index) const {
    if (index >= count_) return nullptr;
    const auto& hand = hands_[index];
    return hand.palette ? &hand : nullptr;
  }

 private:
  static constexpr unsigned kMaxHands = 16;
  unsigned count_ = 0;
  WaveHand hands_[kMaxHands]{};
};

struct WaveFrame {
  const WaveHand* hand = nullptr;
  float x = 0, y = 0, scale = 1;
  float elbow = 0, wrist = 0;
  float coverX = 0, coverY = 0;
  unsigned coverOpacity = 0;
};

}  // namespace keshin2d
