#pragma once

#include <iterator>

#include "DemoMotion.h"
#include "TouchMotion.h"

namespace keshin2d {

class LiveMotion {
 public:
  void reset(uint32_t nowMs, TouchMotion touchMotion = kDefaultTouchMotion) {
    *this = {};
    touchMotion_ = touchMotion;
    lastUpdateMs_ = stillSinceMs_ = blinkCycleStartMs_ = nowMs;
  }

  RigPose update(uint32_t nowMs, Rect avatar, bool tracking, int x, int y) {
    const float dt = std::min(nowMs - lastUpdateMs_, 100u) * 0.001f;
    lastUpdateMs_ = nowMs;

    // Use screen pixels to detect motion, including beyond the rig's
    // clamped extremes. Small touch jitter should not reset a pose.
    const bool moved = tracking && std::max(std::abs(x - anchorX_), std::abs(y - anchorY_)) >= 5;
    if (tracking != tracking_ || moved) {
      if (!tracking) advanceGesture(nowMs);
      stillSinceMs_ = nowMs;
      anchorX_ = x;
      anchorY_ = y;
    }
    tracking_ = tracking;

    auto [target, look] = relaxedPose(nowMs);
    if (tracking) {
      look = lookAtTouch(avatar, x, y);
      const auto aim = touchMotion_.headTarget(look);
      target.yaw = std::clamp(touchMotion_.yaw(aim.x) + target.yaw * 0.16f,
                              touchMotion_.yaw(-1), touchMotion_.yaw(1));
      target.pitch = std::clamp(touchMotion_.pitch(aim.y) + target.pitch * 0.23f,
                                touchMotion_.pitch(-1), touchMotion_.pitch(1));
      target.roll = touchMotion_.roll(aim.x) + target.roll * 0.45f;
      target.lift *= 0.60f;
    }

    const float headBlend = 1.0f - std::exp(-dt / (tracking ? touchMotion_.headLag : 0.16f));
    const float eyeBlend = 1.0f - std::exp(-dt / (tracking ? touchMotion_.eyeLag : 0.075f));
    const float yaw = head_.yaw / touchMotion_.yaw(1);
    const float pitch = head_.pitch / std::abs(touchMotion_.pitch(head_.pitch < 0 ? -1 : 1));
    gaze_.x += (std::clamp(look.x - touchMotion_.gazeShare * yaw, -1.0f, 1.0f) - gaze_.x) * eyeBlend;
    gaze_.y += (std::clamp(look.y - touchMotion_.gazeShare * pitch, -1.0f, 1.0f) - gaze_.y) * eyeBlend;
    head_.yaw += (target.yaw - head_.yaw) * headBlend;
    head_.pitch += (target.pitch - head_.pitch) * headBlend;
    head_.roll += (target.roll - head_.roll) * headBlend;
    head_.lift += (target.lift - head_.lift) * headBlend;

    RigPose pose{int(std::lround(head_.yaw)), int(std::lround(head_.pitch)), eyes(nowMs)};
    pose.roll = std::round(head_.roll * 256) / 256;
    pose.lift = std::round(head_.lift * 2) / 2;
    pose.sway = hair_.update(float(pose.yaw) / kHeadPoseLimit, dt);
    return pose;
  }

 private:
  struct Head {
    float yaw = 0, pitch = 0, roll = 0, lift = 0;
  };

  struct RelaxedPose {
    Head head;
    LookTarget look;
  };

  struct Gesture {
    uint16_t pauseMs, holdMs;
    RelaxedPose pose;
  };

  inline static constexpr Gesture kGestures[] = {
      {1420, 620, {{56, -13, -0.018f, -0.70f}, {0.68f, -0.20f}}},
      {2110, 780, {{-51, 10, 0.028f, 0.35f}, {-0.64f, 0.11f}}},
      {1660, 850, {{15, -39, -0.046f, -1.25f}, {0.24f, -0.73f}}},
      {1840, 440, {{-18, 30, 0.018f, 0.75f}, {-0.28f, 0.64f}}},
      {1530, 720, {{-45, -26, 0.033f, -0.90f}, {-0.54f, -0.65f}}},
      {2270, 510, {{35, 18, -0.029f, 0.70f}, {0.51f, 0.59f}}},
  };

  static float ease(uint32_t elapsed, uint32_t start, uint32_t duration) {
    if (elapsed <= start) return 0;
    const float t = float(std::min(elapsed - start, duration)) / duration;
    return t * t * (3 - 2 * t);
  }

  void advanceGesture(uint32_t nowMs) {
    gestureIndex_ = (gestureIndex_ + 1) % std::size(kGestures);
    stillSinceMs_ = nowMs;
  }

  RelaxedPose relaxedPose(uint32_t nowMs) {
    const auto& gesture = kGestures[gestureIndex_];
    const uint32_t age = nowMs - stillSinceMs_;
    const uint32_t headStart = gesture.pauseMs + 155;
    const uint32_t headRelease = headStart + 485 + gesture.holdMs;
    if (age >= headRelease + 745) {
      advanceGesture(nowMs);
      return {};
    }
    // The eyes find the next point before the head follows it. Both
    // return to rest with gentle starts and stops.
    const float gaze = ease(age, gesture.pauseMs, 200) - ease(age, headRelease - 95, 490);
    const float head = ease(age, headStart, 485) - ease(age, headRelease, 745);
    const auto& p = gesture.pose;
    return {{p.head.yaw * head, p.head.pitch * head, p.head.roll * head, p.head.lift * head},
            {p.look.x * gaze, p.look.y * gaze}};
  }

  float blink(uint32_t nowMs) {
    // Vary the time between blinks independently of the head and touch.
    constexpr uint16_t pauses[] = {2240, 4320, 3150, 4980, 3610, 270, 3940};
    const uint32_t age = nowMs - blinkCycleStartMs_;
    const uint32_t pause = pauses[blinkIndex_];
    if (age < pause) return 0;
    if (age >= pause + 218) {
      blinkCycleStartMs_ = nowMs;
      blinkIndex_ = (blinkIndex_ + 1) % std::size(pauses);
      return 0;
    }
    return ease(age, pause, 70) - ease(age, pause + 105, 113);
  }

  unsigned eyes(uint32_t nowMs) {
    // Keep the current gaze tile near its boundary while the pose settles.
    constexpr float stepX = 2.0f / (kGazeColumns - 1);
    constexpr float stepY = 2.0f / (kGazeRows - 1);
    const float centerX = stepX * (openEyes_ % kGazeColumns) - 1;
    const float centerY = stepY * (openEyes_ / kGazeColumns) - 1;
    const float x = std::abs(gaze_.x - centerX) < stepX * 0.5f + 0.025f ? centerX : gaze_.x;
    const float y = std::abs(gaze_.y - centerY) < stepY * 0.5f + 0.025f ? centerY : gaze_.y;
    const unsigned variant = eyeVariant(x, y, blink(nowMs));
    if (variant < kGazeCount) openEyes_ = variant;
    return variant;
  }

  Head head_;
  LookTarget gaze_;
  HairSpring hair_;
  TouchMotion touchMotion_ = kDefaultTouchMotion;
  uint32_t lastUpdateMs_ = 0, stillSinceMs_ = 0, blinkCycleStartMs_ = 0;
  unsigned gestureIndex_ = 0, blinkIndex_ = 0, openEyes_ = kCenterGaze;
  int anchorX_ = 0, anchorY_ = 0;
  bool tracking_ = false;
};

}  // namespace keshin2d
