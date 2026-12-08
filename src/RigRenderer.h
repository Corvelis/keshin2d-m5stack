#pragma once

#include "Character.h"
#include "RigPack.h"
#include "StageFacePack.h"
#include "WavePack.h"

namespace keshin2d {

inline constexpr uint16_t kRigBackground = 0x1083;

struct RigPose {
  int yaw = 0;
  int pitch = 0;
  unsigned eyes = kCenterGaze;
  unsigned mouth = 0;
  unsigned leftEyes = kGazeCount + kBlinkCount;
  float roll = 0;
  float lift = 0;
  float sway = 0;
  uint8_t mouthRelax = 0;  // Blend toward the adjacent smaller opening, out of 32.
  int8_t stageTint = 0;     // Negative shades the brow, positive warms the lower face.
  uint8_t stageTears = 0;   // Opacity out of 32.
  uint8_t stageTearPhase = 0;
  StageFace stageFace = StageFace::None;
  int8_t stageMouthFlex = 0;  // Change in height as a fraction of 64.
};

struct RigTransform {
  float scale = 1;
  float x = 0, y = 0;

  static RigTransform fit(Rect source, Rect target) {
    const float scale = std::min(float(target.w) / source.w, float(target.h) / source.h);
    return {scale, (target.w - source.w * scale) * 0.5f,
            (target.h - source.h * scale) * 0.5f};
  }
};

inline bool operator==(RigTransform a, RigTransform b) {
  return a.scale == b.scale && a.x == b.x && a.y == b.y;
}

Rect motionDamage(const RigScene& scene, Rect canvas, RigPose first, RigPose next, RigTransform transform = {});
Rect waveDamage(Rect canvas, const WaveFrame& wave);
Rect stageFaceDamage(const RigScene& scene, Rect canvas, RigPose pose, RigTransform transform,
                     StageFaceArt art);

// Rasterize each textured part in the model's original draw order. The
// caller owns a full RGB565 image and a one-byte-per-pixel stencil.
void drawRig(const RigScene& scene, Rect canvas, Rect clip, uint16_t* output, uint8_t* stencil,
             const uint16_t* features, unsigned expression, unsigned browOverlay, RigPose pose,
             int firstBufferRow = 0, uint16_t background = kRigBackground, RigTransform transform = {},
             const WaveFrame& wave = {}, StageFaceArt stage = {},
             const WaveFrame& secondHand = {}, const uint32_t* hairPalette = nullptr,
             unsigned formLight = 0);

Rect eyeDamage(const RigScene& scene, Rect canvas, RigPose pose, RigTransform transform = {});

}  // namespace keshin2d
