#pragma once

#include "RigRenderer.h"

#include <cmath>

namespace keshin2d {

struct DemoPose {
  RigPose rig;
  unsigned expression;
};

inline unsigned eyeVariant(float gazeX, float gazeY, float closure) {
  const unsigned blink = std::lround(std::clamp(closure, 0.0f, 1.0f) * kBlinkCount);
  if (blink) return kGazeCount + blink - 1;
  const unsigned col = std::lround((std::clamp(gazeX, -1.0f, 1.0f) + 1) * ((kGazeColumns - 1) / 2.0f));
  const unsigned row = std::lround((std::clamp(gazeY, -1.0f, 1.0f) + 1) * ((kGazeRows - 1) / 2.0f));
  return row * kGazeColumns + col;
}

inline DemoPose sampleDemo(const AssetPack& pack, uint64_t elapsedUs) {
  const uint64_t position = (elapsedUs % pack.durationUs()) * pack.sampleRate();
  const unsigned index = std::min(unsigned(position / 1000000), pack.keyCount() - 1);
  const MotionKey a = pack.motion(index), b = pack.motion((index + 1) % pack.keyCount());
  const float t = (position % 1000000) * 0.000001f;
  const auto blend = [t](float first, float last) { return first + (last - first) * t; };
  const float gazeX = blend(a.gazeX, b.gazeX) / 127, gazeY = blend(a.gazeY, b.gazeY) / 127;
  const float mouthAmount = (a.vowel == b.vowel ? blend(a.mouthAmount, b.mouthAmount) : a.mouthAmount) / 255;
  RigPose rig;
  rig.yaw = std::lround(blend(a.yaw, b.yaw));
  rig.pitch = std::lround(blend(a.pitch, b.pitch));
  rig.roll = blend(a.roll, b.roll) * 0.001f;
  rig.lift = blend(a.lift, b.lift) / 16;
  rig.eyes = eyeVariant(gazeX, gazeY, 1 - blend(a.eyeR, b.eyeR) / 255);
  rig.leftEyes = eyeVariant(gazeX, gazeY, 1 - blend(a.eyeL, b.eyeL) / 255);
  if (a.vowel && mouthAmount > 0.16f) {
    rig.mouth = kMouthCount + 1 + (a.vowel - 1) * kVowelLevels + unsigned(mouthAmount > 0.57f);
  }
  return {rig, a.expression};
}

// An on-device spring gives the hair and earrings inertia even when the
// head is being driven by a touch instead of the demo's control curves.
class HairSpring {
public:
  void reset(float yaw) { previousYaw_ = yaw; bend_ = speed_ = 0; }

  float update(float yaw, float dt) {
    if (dt <= 0) return bend_;
    const float goal = std::clamp((previousYaw_ - yaw) * 0.8f / dt, -5.0f, 5.0f);
    previousYaw_ = yaw;
    const unsigned steps = std::max(1L, std::lround(dt / 0.008f));
    const float step = dt / steps;
    for (unsigned i = 0; i < steps; ++i) {
      speed_ += ((goal - bend_) * 240 - speed_ * 15) * step;
      bend_ += speed_ * step;
    }
    return std::round(std::clamp(bend_, -6.0f, 6.0f) * 8) / 8;
  }

private:
  float previousYaw_ = 0, bend_ = 0, speed_ = 0;
};

}  // namespace keshin2d
