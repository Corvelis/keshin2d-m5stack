#pragma once

#include "AssetPack.h"

namespace keshin2d {

struct RigExpression {
  const char* label;
  unsigned browOverlay;
  const uint8_t* compressed;
  size_t length;
};

class RigPack {
public:
  bool begin(const AssetPack& pack) {
    const size_t size = pack.rigBytes();
    if (size < kHeaderBytes) return false;
    data_ = pack.rigData();
    decodedSize_ = read32(data_);
    compressedSize_ = read32(data_ + 4);
    count_ = read16(data_ + 8);
    if (count_ != kExpressionCount || read16(data_ + 10) != 2 ||
        decodedSize_ == 0 || decodedSize_ > 4 * 1024 * 1024) return false;
    const size_t table = kHeaderBytes + count_ * kEntryBytes;
    if (table > size || compressedSize_ == 0 || compressedSize_ > size - table) return false;
    compressed_ = data_ + table;
    size_t expected = table + compressedSize_;
    for (unsigned i = 0; i < count_; ++i) {
      const uint8_t* p = entry(i);
      const size_t offset = read32(p + 16), length = read32(p + 20);
      if (p[0] == 0 || p[11] != 0 || read32(p + 12) > 32 ||
          offset != expected || length != kFrameRecordBytes || length > size - expected) return false;
      expected += length;
    }
    if (size - expected <= 9) return false;
    atlas_ = data_ + expected;
    atlasBytes_ = size - expected;
    const size_t decoded = atlasDecodedSize();
    if (!decoded || decoded > 5 * 1024 * 1024) return false;
    for (unsigned i = 0; i < count_; ++i) {
      if (!faceReadyBytes(i) || faceReadyBytes(i) > decoded) return false;
    }
    return true;
  }

  unsigned count() const { return count_; }
  const uint8_t* compressed() const { return compressed_; }
  size_t compressedSize() const { return compressedSize_; }
  size_t decodedSize() const { return decodedSize_; }
  size_t atlasDecodedSize() const { return read32(atlas_); }
  const uint8_t* atlasProperties() const { return atlas_ + 4; }
  const uint8_t* atlasCompressed() const { return atlas_ + 9; }
  size_t atlasCompressedSize() const { return atlasBytes_ - 9; }
  size_t faceReadyBytes(unsigned index) const { return read32(data_ + read32(entry(index) + 16)); }
  RigExpression expression(unsigned i) const {
    const uint8_t* p = entry(i);
    return {reinterpret_cast<const char*>(p), read32(p + 12), data_ + read32(p + 16) + 4,
            read32(p + 20) - 4};
  }

private:
  static constexpr size_t kHeaderBytes = 12;
  static constexpr size_t kEntryBytes = 24;
  static constexpr size_t kFrameRecordBytes = (1 + 16 + 19 + 19 + 7 + 7) * 4;
  const uint8_t* entry(unsigned i) const { return data_ + kHeaderBytes + i * kEntryBytes; }
  const uint8_t* data_ = nullptr;
  const uint8_t* compressed_ = nullptr;
  const uint8_t* atlas_ = nullptr;
  size_t atlasBytes_ = 0;
  size_t decodedSize_ = 0, compressedSize_ = 0;
  unsigned count_ = 0;
};

inline constexpr unsigned kPoseSide = 5;
inline constexpr unsigned kPoseSamples = kPoseSide * kPoseSide;
inline constexpr int kDisplacementStep = 5;
inline constexpr int kHeadPoseLimit = 256;
inline constexpr unsigned kRigGroups = 5;
inline constexpr unsigned kMaxRigColumns = 64;
inline constexpr unsigned kMaxRigLayers = 80;
inline constexpr unsigned kTextureVariants[kRigGroups + 1] = {
    1, kMouthCount + 1 + kVowelCount * kVowelLevels, kGazeCount + kBlinkCount, kGazeCount + kBlinkCount,
    kGazeRows + kBlinkCount, kGazeRows + kBlinkCount,
};

enum RigLayerFlags : unsigned {
  FaceStencil = 1, ClippedToFace = 2, Multiply = 4, BrowOverlay = 8, LinearSampling = 16,
  HairTint = 32, HairOverlay = 64
};
enum RigMotion : unsigned { FixedPart, HeadPart, RearHair, HairTuft, Earring, AnchoredPart };

struct RigLayer {
  unsigned width, height, columns, rows, group, flags, motion;
  uint32_t expressions;
  const uint16_t* texture;
  const int16_t* points;

  size_t texels() const { return size_t(width) * height; }
  size_t vertices() const { return size_t(columns) * rows; }
};

class RigScene {
public:
  bool begin(const uint8_t* data, size_t size, unsigned expressions = kExpressionCount) {
    if (size < kHeaderBytes || !expressions || expressions > kExpressionCount) return false;
    data_ = data;
    layerCount_ = read32(data);
    paletteCount_ = read32(data + 4);
    pivotX_ = int16_t(read16(data + 8)) / 16.0f;
    pivotY_ = int16_t(read16(data + 10)) / 16.0f;
    if (!layerCount_ || layerCount_ > kMaxRigLayers || !paletteCount_ || paletteCount_ > 65536) return false;
    const size_t table = kHeaderBytes + layerCount_ * kLayerBytes;
    if (table > size || paletteCount_ * 4U > size - table) return false;
    palette_ = reinterpret_cast<const uint32_t*>(data + table);
    if (palette_[0] != 0) return false;
    const size_t payload = table + paletteCount_ * 4;
    size_t groupTexels[kRigGroups + 1]{};
    bool hasFaceStencil = false;
    for (unsigned i = 0; i < layerCount_; ++i) {
      const uint8_t* p = entry(i);
      const unsigned w = read16(p), h = read16(p + 2), cols = read16(p + 4), rows = read16(p + 6);
      const unsigned group = p[8], flags = p[9];
      if (!w || !h || w > 512 || h > 512 || cols < 2 || cols > kMaxRigColumns ||
          rows < 2 || rows > kMaxRigColumns || group > kRigGroups ||
          read16(p + 10) > AnchoredPart) return false;
      const unsigned blendFlags = flags & ~(LinearSampling | HairTint | HairOverlay);
      if (blendFlags != 0 && blendFlags != FaceStencil && blendFlags != ClippedToFace &&
          blendFlags != (ClippedToFace | Multiply) && blendFlags != BrowOverlay) return false;
      if ((flags & LinearSampling) && (!group || (blendFlags & (FaceStencil | Multiply)))) return false;
      if ((flags & HairOverlay) && (group || blendFlags || !(flags & HairTint))) return false;
      const size_t texture = read32(p + 16), points = read32(p + 20);
      const size_t coordinates = size_t(cols) * rows * 2;
      const unsigned extra = read16(p + 10) == AnchoredPart ? 1 : 0;
      if (!within(points, coordinates * (2 + kPoseSamples + extra), payload, size)) return false;
      const RigLayer part = layer(i);
      bool moving = false;
      bounds_[i] = meshBounds(part, moving);
      moves_[i] = moving || part.motion != FixedPart || part.expressions != ((1U << expressions) - 1);
      const size_t texels = size_t(w) * h;
      if (!group && !within(texture, texels * 2, payload, size)) return false;
      if (group) {
        if (groupTexels[group] != 0 && groupTexels[group] != texels) return false;
        groupTexels[group] = texels;
      }
      if ((flags & ClippedToFace) && !hasFaceStencil) return false;
      hasFaceStencil |= (flags & FaceStencil) != 0;
    }
    if (!hasFaceStencil) return false;
    featureTexels_ = 0;
    for (unsigned i = 1; i <= kRigGroups; ++i) {
      if (!groupTexels[i]) return false;
      featureOffsets_[i] = featureTexels_;
      featureTexels_ += groupTexels[i] * kTextureVariants[i];
    }
    return true;
  }

  unsigned layerCount() const { return layerCount_; }
  Rect bounds(unsigned i) const { return bounds_[i]; }
  bool moves(unsigned i) const { return moves_[i]; }
  unsigned motion(unsigned i) const { return read16(entry(i) + 10); }
  const uint32_t* palette() const { return palette_; }
  unsigned paletteCount() const { return paletteCount_; }
  float pivotX() const { return pivotX_; }
  float pivotY() const { return pivotY_; }
  size_t featureBytes() const { return featureTexels_ * 2; }
  bool copyFeatures(RigExpression expression, const uint8_t* atlas, size_t size, uint16_t* output) const {
    auto* dest = reinterpret_cast<uint8_t*>(output);
    size_t cursor = 0;
    for (unsigned group = 1; group <= kRigGroups; ++group) {
      const size_t end = group == kRigGroups ? featureTexels_ : featureOffsets_[group + 1];
      const unsigned variants = kTextureVariants[group];
      const size_t frameBytes = (end - featureOffsets_[group]) * 2 / variants;
      for (unsigned shape = 0; shape < variants; ++shape) {
        if (cursor + 4 > expression.length) return false;
        const size_t offset = read32(expression.compressed + cursor);
        if ((offset & 1) || offset > size || frameBytes > size - offset) return false;
        std::memcpy(dest, atlas + offset, frameBytes);
        cursor += 4;
        dest += frameBytes;
      }
    }
    return cursor == expression.length;
  }
  RigLayer layer(unsigned i) const {
    const uint8_t* p = entry(i);
    return {read16(p), read16(p + 2), read16(p + 4), read16(p + 6), p[8], p[9], read16(p + 10), read32(p + 12),
            reinterpret_cast<const uint16_t*>(data_ + read32(p + 16)),
            reinterpret_cast<const int16_t*>(data_ + read32(p + 20))};
  }
  const uint16_t* feature(const RigLayer& layer, const uint16_t* bank, unsigned variant) const {
    return bank + featureOffsets_[layer.group] + variant * layer.texels();
  }

private:
  static constexpr size_t kHeaderBytes = 12;
  static constexpr size_t kLayerBytes = 24;
  static bool within(size_t off, size_t len, size_t start, size_t end) {
    return !(off & 1) && off >= start && off <= end && len <= end - off;
  }
  static Rect meshBounds(const RigLayer& layer, bool& moving) {
    const size_t stride = layer.vertices() * 2;
    const auto* poses = reinterpret_cast<const int8_t*>(layer.points + stride);
    int left = INT16_MAX, top = INT16_MAX, right = INT16_MIN, bottom = INT16_MIN;
    for (unsigned pose = 0; pose < kPoseSamples; ++pose) {
      const int8_t* offset = poses + pose * stride;
      for (size_t i = 0; i < stride; i += 2) {
        const int x = layer.points[i] + kDisplacementStep * offset[i];
        const int y = layer.points[i + 1] + kDisplacementStep * offset[i + 1];
        moving |= (offset[i] | offset[i + 1]) != 0;
        left = std::min(left, x);
        right = std::max(right, x);
        top = std::min(top, y);
        bottom = std::max(bottom, y);
      }
    }
    const int x = left >> 4, y = top >> 4;
    return {x, y, ((right + 15) >> 4) - x, ((bottom + 15) >> 4) - y};
  }
  const uint8_t* entry(unsigned i) const { return data_ + kHeaderBytes + i * kLayerBytes; }
  const uint8_t* data_ = nullptr;
  const uint32_t* palette_ = nullptr;
  unsigned layerCount_ = 0, paletteCount_ = 0;
  float pivotX_ = 0, pivotY_ = 0;
  Rect bounds_[kMaxRigLayers]{};
  bool moves_[kMaxRigLayers]{};
  size_t featureOffsets_[kRigGroups + 1]{};
  size_t featureTexels_ = 0;
};

}  // namespace keshin2d
