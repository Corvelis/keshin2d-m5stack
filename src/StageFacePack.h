#pragma once

#include "Character.h"
#include "RigPack.h"

namespace keshin2d {

enum class StageFace : uint8_t { None, Cry, Astonished, Clench, Shout, Huff };
inline constexpr unsigned kStageFaceCount = static_cast<unsigned>(StageFace::Huff);
// The pack keeps the original record layout with six texture slots.
inline constexpr unsigned kStagePartSlots = kRigGroups + 1;
inline constexpr size_t kStagePartBytes = 16;
inline constexpr size_t kStageFaceBytes = 4 + kStagePartSlots * kStagePartBytes;
// Each face with artwork has a mouth; entirely empty records use the live rig.
inline constexpr size_t kStageMouthOffsetField = 4 + 12;

struct StagePart {
  const uint16_t* pixels = nullptr;
  unsigned width = 0, height = 0;
  float x = 0, y = 0, spanX = 0, spanY = 0;
};

struct StageFaceArt {
  const uint8_t* data = nullptr;
  const uint8_t* record = nullptr;
  const uint32_t* palette = nullptr;

  unsigned browOpacity() const { return record[0]; }
  bool mouthOutsideFace() const { return record[1]; }
  bool hasPaintedTears() const { return record[2]; }

  StagePart part(unsigned group) const {
    if (!record || !group || group > kRigGroups) return {};
    const uint8_t* p = record + 4 + (group - 1) * kStagePartBytes;
    const size_t offset = read32(p + 12);
    if (!offset) return {};
    return {reinterpret_cast<const uint16_t*>(data + offset), read16(p), read16(p + 2),
            int16_t(read16(p + 4)) / 16.0f, int16_t(read16(p + 6)) / 16.0f,
            read16(p + 8) / 16.0f, read16(p + 10) / 16.0f};
  }
};

inline size_t stageFaceDecodedBytes(const uint8_t* data, size_t size) {
  if (size <= 8 || std::memcmp(data, "K2F2", 4)) return 0;
  const size_t bytes = read32(data + 4);
  return bytes <= 384 * 1024 ? bytes : 0;
}

class StageFacePack {
 public:
  bool begin(const uint8_t* data, size_t size) {
    data_ = nullptr;
    if (size < 4) return false;
    const unsigned count = read16(data + 2);
    const size_t table = 4 + count * kStageFaceBytes;
    if (size < table || !count || count > kCharacterCount * kStageFaceCount ||
        count % kStageFaceCount) return false;
    const unsigned colors = read16(data);
    const size_t textures = table + colors * sizeof(uint32_t);
    if (!colors || textures > size || read32(data + table) != 0) return false;
    for (unsigned i = 0; i < count; ++i) {
      const uint8_t* record = data + 4 + i * kStageFaceBytes;
      if (std::all_of(record, record + kStageFaceBytes, [](uint8_t b) { return b == 0; })) continue;
      if (record[0] > 32 || record[1] > 1 || record[2] > 1 || record[3]) return false;
      for (unsigned group = 1; group <= kStagePartSlots; ++group) {
        const uint8_t* p = record + 4 + (group - 1) * kStagePartBytes;
        const unsigned w = read16(p), h = read16(p + 2);
        const size_t offset = read32(p + 12);
        if (!offset && !w && !h && group >= 2) continue;
        if (!w || !h || w > 320 || h > 336 || !read16(p + 8) || !read16(p + 10) ||
            offset < textures || offset > size || (offset & 1) || size_t(w) * h * 2 > size - offset) return false;
        const auto* pixels = reinterpret_cast<const uint16_t*>(data + offset);
        if (std::any_of(pixels, pixels + w * h, [colors](auto color) { return color >= colors; })) return false;
      }
    }
    data_ = data;
    palette_ = reinterpret_cast<const uint32_t*>(data + table);
    count_ = count;
    return true;
  }

  StageFaceArt face(Character character, StageFace face) const {
    return faceAt(static_cast<unsigned>(character), face);
  }

  StageFaceArt faceAt(unsigned c, StageFace face) const {
    const unsigned f = static_cast<unsigned>(face);
    if (!data_ || c >= count_ / kStageFaceCount || !f || f > kStageFaceCount) return {};
    const auto* record = data_ + 4 + (c * kStageFaceCount + f - 1) * kStageFaceBytes;
    if (!read32(record + kStageMouthOffsetField)) return {};
    return {data_, record, palette_};
  }

 private:
  const uint8_t* data_ = nullptr;
  const uint32_t* palette_ = nullptr;
  unsigned count_ = 0;
};

}  // namespace keshin2d
