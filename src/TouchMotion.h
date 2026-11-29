#pragma once

#include <cmath>

#include "RigPack.h"

namespace keshin2d {

struct LookTarget {
  float x = 0;
  float y = 0;
};

inline LookTarget lookAtTouch(Rect area, int x, int y) {
  constexpr float range = 0.32f;
  return {
      std::clamp((x - (area.x + area.w * 0.5f)) / (area.w * range), -1.0f, 1.0f),
      std::clamp((y - (area.y + area.h * 0.5f)) / (area.h * range), -1.0f, 1.0f),
  };
}

struct TouchMotion {
  float headLag, eyeLag, gazeShare;
  float yawScale, upScale, downScale, rollScale;
  bool limitDiagonal = false;

  LookTarget headTarget(LookTarget look) const {
    if (!limitDiagonal) return look;
    return {look.x * std::sqrt(1 - 0.5f * look.y * look.y),
            look.y * std::sqrt(1 - 0.5f * look.x * look.x)};
  }

  float yaw(float x) const { return x * yawScale * kHeadPoseLimit; }
  float pitch(float y) const { return y * (y < 0 ? upScale : downScale) * kHeadPoseLimit; }
  float roll(float x) const { return x * rollScale; }
};

inline constexpr TouchMotion kDefaultTouchMotion{
    0.090f, 0.061f, 0.55f, 21.0f / 24, 13.0f / 16, 13.0f / 23, -10.0f / 256,
};
inline constexpr TouchMotion kAiroguTouchMotion{
    0.078f, 0.043f, 0.42f, 0.91f, 0.88f, 0.76f, 7.0f / 256, true,
};

}  // namespace keshin2d
