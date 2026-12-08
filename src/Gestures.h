#pragma once

#include "StageAction.h"

namespace keshin2d {

enum class HandShape : uint8_t { Open, Relax, Peace, Thumb, Heart, Paw, Back, Mic, None };
enum class HandMotion : uint8_t { Wave, Raise, Pose, Cheer, Fidget, Beckon, Shrug, Sing };

struct Gesture {
  const char* label;
  HandShape left, right;
  HandMotion motion;
  uint32_t duration;
};

inline constexpr Gesture kGestures[] = {
    {"Wave", HandShape::None, HandShape::Open, HandMotion::Wave, 2500},
    {"Bye", HandShape::Open, HandShape::None, HandMotion::Wave, 2450},
    {"Both wave", HandShape::Open, HandShape::Open, HandMotion::Wave, 2600},
    {"Peace", HandShape::None, HandShape::Peace, HandMotion::Pose, 2100},
    {"Raise hand", HandShape::None, HandShape::Open, HandMotion::Raise, 2250},
    {"Double peace", HandShape::Peace, HandShape::Peace, HandMotion::Pose, 2300},
    {"Cheer", HandShape::Open, HandShape::Open, HandMotion::Cheer, 2300},
    {"Fidget", HandShape::Back, HandShape::Back, HandMotion::Fidget, 2700},
    {"Beckon", HandShape::None, HandShape::Relax, HandMotion::Beckon, 2500},
    {"Shrug", HandShape::Open, HandShape::Open, HandMotion::Shrug, 2000},
    {"Thumbs up", HandShape::None, HandShape::Thumb, HandMotion::Pose, 2200},
    {"Paws", HandShape::Paw, HandShape::Paw, HandMotion::Cheer, 2400},
    {"Finger heart", HandShape::None, HandShape::Heart, HandMotion::Pose, 2250},
    {"Sing demo", HandShape::None, HandShape::Mic, HandMotion::Sing, 5800},
};

inline const WaveHand* gestureHand(const Gesture& gesture, unsigned side, const WavePack& assets) {
  const auto shape = side ? gesture.right : gesture.left;
  if (shape == HandShape::None) return nullptr;
  return assets.handAt(side * unsigned(HandShape::None) + unsigned(shape));
}

struct GestureCrop {
  float zoom;
  float bottom;
};

inline GestureCrop gestureCrop(Character character, bool alternate) {
  // The crop bottom is a fraction of the fitted avatar height. The two
  // Airogu crops sit above the hands painted on the notebook.
  switch (character) {
    case Character::Chiwa: return alternate ? GestureCrop{1.21f, .84f} : GestureCrop{1.18f, .89f};
    case Character::Airogu: return alternate ? GestureCrop{1.28f, .774f} : GestureCrop{1.36f, .754f};
    case Character::Kurage: return alternate ? GestureCrop{1.25f, .835f} : GestureCrop{1.22f, .852f};
    default: return {1, 1};
  }
}

inline RigTransform gestureCamera(Rect canvas, RigTransform camera, GestureCrop crop, float close) {
  const float zoom = 1 + (crop.zoom - 1) * close;
  return {camera.scale * zoom, camera.x * zoom + canvas.w * .5f * (1 - zoom),
          camera.y * zoom + canvas.h * (1 - crop.bottom * crop.zoom) * close};
}

inline WaveFrame gestureFrame(const Gesture& gesture, float time, float duration, unsigned side,
                              Rect canvas, Rect authored, RigTransform camera, const WaveHand* art,
                              float headSway, float close) {
  if (!art) return {};
  const float lift = stageEase(0, 0.42f, time) *
      (1 - stageEase(duration - 0.58f, duration - 0.20f, time));
  if (lift < 0.025f) return {};
  const float direction = side == 0 ? 1.0f : -1.0f;
  const float pulse = std::sin((time - 0.42f) * 9.0f + side * 0.8f);
  float x = headSway * 0.28f;
  float y = 0.45f * (1 - lift);
  float elbow = direction * 0.10f, wrist = -direction * 0.04f;
  switch (gesture.motion) {
    case HandMotion::Wave: {
      const float swing = pulse * (1 - .4f * close);
      elbow += direction * 0.13f * swing;
      wrist += direction * 0.29f * swing;
      break;
    }
    case HandMotion::Raise: y -= 0.07f * lift; elbow = -direction * 0.06f; break;
    case HandMotion::Pose: x += direction * 9 * lift; wrist -= direction * 0.16f; break;
    case HandMotion::Cheer:
      y -= (0.035f + 0.035f * pulse) * lift;
      elbow -= direction * 0.14f * pulse;
      break;
    case HandMotion::Fidget:
      x += direction * (43 + 4 * pulse) * lift;
      y += 0.12f * lift;
      elbow += direction * 0.32f;
      wrist += 0.11f * pulse;
      break;
    case HandMotion::Beckon:
      x += direction * 12 * lift;
      wrist += direction * (0.28f + 0.42f * pulse);
      break;
    case HandMotion::Shrug:
      x += direction * 29 * lift;
      y += 0.045f * lift;
      elbow -= direction * 0.24f;
      wrist -= direction * 0.35f;
      break;
    case HandMotion::Sing:
      x += direction * (27 + 3 * std::sin(time * 4)) * lift;
      y += 0.075f * lift;
      elbow = direction * 0.41f;
      wrist = -direction * 0.31f;
      break;
  }
  const unsigned cover = unsigned(std::lround(lift * 32));
  const float authoredX = camera.x + authored.w * art->elbowX * .001f * camera.scale;
  const float authoredY = camera.y + authored.h * art->elbowY * .001f * camera.scale;
  const bool openPalm = (side ? gesture.right : gesture.left) == HandShape::Open;
  const float inset = openPalm ? .225f : .21f;
  const float elbowX = authoredX + (canvas.w * (side ? 1 - inset : inset) - authoredX) * close;
  const float elbowY = authoredY + (canvas.h * 1.02f - authoredY) * close;
  const float shiftY = authored.h * y * camera.scale;
  // Keep the sleeve attached through the bottom crop at the peak of the
  // gesture. The forearm and wrist still rotate above it.
  const float rise = shiftY + std::max(0.0f, -canvas.h * .02f - shiftY) * close;
  return {art, elbowX + x * camera.scale, elbowY + rise,
          camera.scale, elbow, wrist, camera.x, camera.y, cover};
}

inline StageFrame gesturePerformance(const Gesture& gesture, uint32_t elapsed, Rect screen,
                                      Rect authored, RigTransform camera, DemoPose rest,
                                      const WavePack& hands, Character character, bool alternate) {
  StageFrame frame{rest, camera, {}};
  if (elapsed >= gesture.duration) return frame;
  const float time = elapsed * .001f;
  const float duration = gesture.duration * .001f;
  const float close = stageEase(0, .32f, time) * (1 - stageEase(duration - .33f, duration, time));
  frame.camera = gestureCamera(screen, camera, gestureCrop(character, alternate), close);
  auto& pose = frame.face.rig;
  pose.roll += .026f * close * std::sin(time * 5);
  pose.lift -= 1.5f * close * std::sin(time * 8);
  const float blink = std::max(0.0f, 1 - std::abs(time - 1.33f) / .115f);
  pose.eyes = pose.leftEyes = eyeVariant(0, 0, blink);
  if (gesture.motion == HandMotion::Sing) {
    // The demo steps through the same painted vowels as the idle playback.
    constexpr unsigned vowels[] = {1, 2, 3, 1, 4, 5, 1, 2, 5, 4, 1, 3};
    const float beat = std::max(0.0f, time - .50f) * 3.15f;
    const unsigned syllable = unsigned(beat);
    const float opening = close * std::sin(3.1415927f * (beat - syllable));
    if (opening > .13f) {
      const unsigned vowel = vowels[syllable % std::size(vowels)];
      pose.mouth = kMouthCount + 1 + (vowel - 1) * kVowelLevels + unsigned(opening > .67f);
    }
  }
  frame.wave = gestureFrame(gesture, time, duration, 0, screen, authored, frame.camera,
                            gestureHand(gesture, 0, hands), pose.sway, close);
  frame.secondHand = gestureFrame(gesture, time, duration, 1, screen, authored, frame.camera,
                                  gestureHand(gesture, 1, hands), pose.sway, close);
  return frame;
}

}  // namespace keshin2d
