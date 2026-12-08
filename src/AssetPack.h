#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace keshin2d {

inline constexpr unsigned kGazeColumns = 5;
inline constexpr unsigned kGazeRows = 3;
inline constexpr unsigned kGazeCount = kGazeColumns * kGazeRows;
inline constexpr unsigned kBlinkCount = 4;
inline constexpr unsigned kMouthCount = 5;
inline constexpr unsigned kVowelCount = 5;
inline constexpr unsigned kVowelLevels = 2;
inline constexpr unsigned kLegacyExpressionCount = 22;
inline constexpr unsigned kExpressionCount = 26;
inline constexpr unsigned kCenterGaze = kGazeCount / 2;

struct Rect {
  int x, y, w, h;

  size_t bytes() const { return static_cast<size_t>(w) * h * 2; }
};

inline bool operator==(const Rect& a, const Rect& b) {
  return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h;
}

inline uint16_t read16(const uint8_t* p) {
  return uint16_t(p[0]) | (uint16_t(p[1]) << 8);
}

inline uint32_t read32(const uint8_t* p) {
  return uint32_t(read16(p)) | (uint32_t(read16(p + 2)) << 16);
}

struct MotionKey {
  int yaw, pitch, roll, lift, gazeX, gazeY;
  unsigned eyeR, eyeL, mouthAmount, vowel, expression;
};

class AssetPack {
public:
  bool begin(const uint8_t* data, size_t size) {
    if (size < kHeaderBytes || std::memcmp(data, "K2D8", 4) != 0) return false;
    width_ = read16(data + 4);
    height_ = read16(data + 6);
    keyCount_ = read16(data + 8);
    sampleRate_ = read16(data + 10);
    durationUs_ = read32(data + 12);
    if (width_ == 0 || height_ == 0 || width_ > 468 || height_ > 468 || ((width_ | height_) & 1)) return false;
    if (keyCount_ < 2 || keyCount_ > 1800 || sampleRate_ == 0 || sampleRate_ > 120 || durationUs_ == 0) return false;
    const uint64_t slots = uint64_t(durationUs_) * sampleRate_;
    if (slots < (keyCount_ - 1) * 1000000ULL || slots > (keyCount_ + 1) * 1000000ULL) return false;
    const size_t rigOffset = kHeaderBytes + keyCount_ * kMotionBytes;
    if (rigOffset >= size) return false;
    data_ = data;
    for (unsigned i = 0; i < keyCount_; ++i) {
      const MotionKey key = motion(i);
      if (key.vowel > kVowelCount || key.expression >= kExpressionCount) return false;
    }
    rigData_ = data + rigOffset;
    rigBytes_ = size - rigOffset;
    return true;
  }

  Rect canvas() const { return {0, 0, width_, height_}; }
  unsigned keyCount() const { return keyCount_; }
  unsigned sampleRate() const { return sampleRate_; }
  uint32_t durationUs() const { return durationUs_; }
  const uint8_t* rigData() const { return rigData_; }
  size_t rigBytes() const { return rigBytes_; }

  MotionKey motion(unsigned index) const {
    const uint8_t* p = data_ + kHeaderBytes + index * kMotionBytes;
    return {int16_t(read16(p)), int16_t(read16(p + 2)), int16_t(read16(p + 4)), int16_t(read16(p + 6)),
            int8_t(p[8]), int8_t(p[9]), p[10], p[11], p[12], p[13], p[14]};
  }

private:
  static constexpr unsigned kHeaderBytes = 16;
  static constexpr unsigned kMotionBytes = 15;
  const uint8_t* data_ = nullptr;
  int width_ = 0, height_ = 0;
  unsigned keyCount_ = 0, sampleRate_ = 0;
  uint32_t durationUs_ = 0;
  const uint8_t* rigData_ = nullptr;
  size_t rigBytes_ = 0;
};

}  // namespace keshin2d
