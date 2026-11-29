#pragma once

#include "RigPack.h"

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
};

Rect motionDamage(const RigScene& scene, Rect canvas, RigPose first, RigPose next);

// Rasterize each textured part in the model's original draw order. The
// caller owns a full RGB565 image and a one-byte-per-pixel stencil.
void drawRig(const RigScene& scene, Rect canvas, Rect clip, uint16_t* output, uint8_t* stencil,
             const uint16_t* features, unsigned expression, unsigned browOverlay, RigPose pose,
             int firstBufferRow = 0, uint16_t background = kRigBackground);

Rect eyeDamage(const RigScene& scene, Rect canvas, RigPose pose);

}  // namespace keshin2d
