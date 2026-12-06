#pragma once

#include "StageAction.h"

namespace keshin2d {

struct HairColor {
  const char* label;
  int shift;
};

inline constexpr HairColor kHairColors[]{
    {"Original", 0}, {"Hue -45", -45}, {"Hue -95", -95},
    {"Hue +145", 145}, {"Hue +80", 80}, {"Hue +25", 25},
};

inline void tintHair(const RigScene& scene, uint32_t* result, int hue) {
  const float angle = hue * 0.017453293f;
  const float s = std::sin(angle), c = std::cos(angle);
  for (unsigned i = 0; i < scene.paletteCount(); ++i) {
    const uint32_t original = scene.palette()[i];
    const float r = float((original >> 11) & 31) / 31;
    const float g = float((original >> 5) & 63) / 63;
    const float b = float(original & 31) / 31;
    const float luma = 0.299f * r + 0.587f * g + 0.114f * b;
    // Keep the dark ink while shifting the fill and the brighter strokes.
    const float weight = stageEase(0.11f, 0.27f, luma);
    const float u = r - luma, v = b - luma;
    const float rr = u * c + v * s, bb = v * c - u * s;
    const float gg = -(0.299f * rr + 0.114f * bb) / 0.587f;
    const auto channel = [luma, weight](float source, float chroma, unsigned levels) {
      return unsigned(std::lround(levels * std::clamp(source + weight * (luma + chroma - source), 0.0f, 1.0f)));
    };
    result[i] = (original & 0xffff0000u) | channel(r, rr, 31) << 11 |
        channel(g, gg, 63) << 5 | channel(b, bb, 31);
  }
}

inline constexpr uint32_t kFormSwapMs = 155, kFormDurationMs = 520;

struct FormEffect {
  RigTransform camera;
  unsigned light;
};

inline FormEffect formEffect(Rect canvas, RigTransform camera, uint32_t elapsed) {
  const bool afterSwap = elapsed >= kFormSwapMs;
  const float light = afterSwap ? 1 - stageEase(kFormSwapMs, kFormDurationMs, elapsed) :
                                  stageEase(0, kFormSwapMs, elapsed);
  const float bounce = afterSwap ? stageEase(kFormSwapMs, 270, elapsed) *
                                  (1 - stageEase(270, 465, elapsed)) : 0;
  const float scale = 1 - .075f * light + .065f * bounce;
  camera.x = canvas.w * (1 - scale) * .5f + camera.x * scale;
  camera.y = canvas.h * (1 - scale) + camera.y * scale;
  camera.scale *= scale;
  return {camera, unsigned(std::lround(24 * light))};
}

}  // namespace keshin2d
