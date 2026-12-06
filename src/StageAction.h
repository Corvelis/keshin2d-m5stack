#pragma once

#include <cmath>
#include <iterator>

#include "DemoMotion.h"

namespace keshin2d {

enum class StageAction : uint8_t { None, Doya, Peek, Wave, CloseUp, Cry, Astonished, Rage, RaiseHand };

struct StageActionInfo {
  const char* label;
  const char* id;
  uint32_t duration;
};

inline constexpr StageActionInfo kStageActions[] = {
    {"", "", 0}, {"Smug", "doya", 3500}, {"Peek", "peek", 5300}, {"Wave", "wave", 3300},
    {"Close-up", "close_up", 5600}, {"Cry", "cry", 5400}, {"Shock", "astonished", 3500},
    {"Rage", "rage", 4350}, {"Raise hand", "raise_hand", 2850},
};
inline constexpr unsigned kStageActionCount = std::size(kStageActions) - 1;
static_assert(kStageActionCount == unsigned(StageAction::RaiseHand));

// Indices of the regular expressions used between the authored stage faces.
enum class StageExpression : uint8_t {
  Angry = 4, Surprise = 5, Worried = 6, EyesShut = 8, Scorn = 9,
  Dark = 14, Tehe = 16, Yay = 17, Grin = 18,
};
static_assert(unsigned(StageExpression::Grin) < kExpressionCount);

inline constexpr bool stageUsesHand(StageAction action) {
  return action == StageAction::Wave || action == StageAction::RaiseHand;
}

inline constexpr uint32_t stageDuration(StageAction action) {
  return unsigned(action) <= kStageActionCount ? kStageActions[unsigned(action)].duration : 0;
}

inline float stageEase(float from, float to, float u) {
  const float x = std::clamp((u - from) / (to - from), 0.0f, 1.0f);
  return x * x * (3 - 2 * x);
}

inline float stageOvershoot(float u, float overshoot) {
  const float x = std::clamp(u, 0.0f, 1.0f) - 1.0f;
  return 1 + (overshoot + 1) * x * x * x + overshoot * x * x;
}

inline void stageMouth(RigPose& pose, float opening) {
  pose.mouth = unsigned(std::ceil(opening));
  pose.mouthRelax = uint8_t(std::lround(32 * (pose.mouth - opening)));
}

struct StageFrame {
  DemoPose face;
  RigTransform camera;
  WaveFrame wave;
  WaveFrame secondHand{};
};

inline WaveFrame stageHandFrame(StageAction action, float u, Rect authored, RigTransform camera,
                                const WaveHand& hand) {
  constexpr float degrees = 0.017453293f;
  constexpr float tau = 6.2831853f;
  const bool raised = action == StageAction::RaiseHand;
  const bool notebook = hand.layers[PropCover].pixels;
  const float duration = stageDuration(action) * 0.001f;
  const float entry = notebook ? 0.27f : 0;
  const float departure = duration - (notebook ? 0.78f : 0.55f);
  if (notebook && (u < entry || u >= departure + 0.50f)) return {};
  const float rise = stageOvershoot((u - entry) / (raised ? 0.42f : 0.55f), 1.2f);
  const float exit = std::clamp((u - departure) / (notebook ? 0.50f : 0.55f), 0.0f, 1.0f);
  const float down = exit * exit * exit;
  const float swing = stageEase(entry + 0.35f, entry + 0.75f, u) *
      (1 - stageEase(departure - 0.45f, departure + 0.05f, u));
  const float phase = tau * (raised ? 2.5f : 2.0f) * (u - entry - 0.50f);
  const float wristRange = hand.layers[Cuff].pixels ? 1.0f : 0.56f;
  float shift = 0.58f * (1 - rise + down);
  float elbow = -(14 * (1 - rise) + 10 * down);
  if (notebook) {
    // Raise the forearm around the sleeve, moving outward first. The elbow
    // sits below the bust crop, so neither its cut edge nor the old grip shows.
    const float lift = std::clamp(rise * (1 - down), 0.0f, 1.04f);
    shift = 0.025f - 0.170f * lift;
    elbow = 61.0f * (1 - lift);
  }
  elbow -= (raised ? 5 : 8) * swing * std::sin(phase);
  const float wrist = (raised ? -2 : 9) * rise * (1 - down) -
      (raised ? 13 : 17) * swing * std::sin(phase - 1.15f);
  const unsigned cover = notebook ? unsigned(std::lround(32 * stageEase(0.24f, 0.31f, u) *
      (1 - stageEase(duration - 0.29f, duration - 0.22f, u)))) : 0;
  return {&hand, camera.x + authored.w * camera.scale * hand.elbowX * 0.001f,
          camera.y + authored.h * camera.scale * (hand.elbowY * 0.001f + shift),
          camera.scale, elbow * degrees, wrist * degrees * wristRange, camera.x, camera.y, cover};
}

inline StageFrame stageFrame(StageAction action, uint32_t elapsed, Rect canvas, DemoPose rest,
                             const WaveHand* hand, Character character, RigTransform camera = {},
                             Rect authored = {}) {
  StageFrame frame{rest, camera, {}};
  if (elapsed >= stageDuration(action)) return frame;
  const float u = elapsed * 0.001f;
  const auto ease = [u](float from, float to) { return stageEase(from, to, u); };
  const auto pulse = [ease](float start, float peak, float hold, float end) {
    return ease(start, peak) * (1 - ease(hold, end));
  };
  const auto blink = [u](float at) {
    const float age = u - at;
    return std::clamp(std::min(age / 0.059f, (0.171f - age) / 0.091f), 0.0f, 1.0f);
  };
  constexpr float tau = 6.2831853f;
  auto& pose = frame.face.rig;
  const auto look = [&](float x, float y, float closure = 0.0f) {
    pose.leftEyes = pose.eyes = eyeVariant(x, y, closure);
  };
  float zoom = 1, dx = 0, dy = 0;
  switch (action) {
    case StageAction::Doya: {
      const float tuck = ease(0, 0.26f) * (1 - ease(0.28f, 0.41f));
      const float lean = stageOvershoot((u - 0.30f) / 0.23f, 1.25f) * (1 - ease(2.5f, 3.3f));
      const float hum = pulse(1.45f, 1.55f, 1.61f, 1.90f);
      zoom += (0.18f + 0.019f * ease(0.60f, 2.40f)) * lean - 0.045f * tuck;
      pose.pitch += std::lround(26 * tuck - 51 * lean - 17 * hum);
      pose.roll += 0.082f * lean + 0.025f * hum;
      pose.yaw += std::lround(18 * lean);
      dy = canvas.h * (0.018f * (tuck - lean) - 0.011f * hum);
      if (u >= 0.20f && u < 2.75f) {
        frame.face.expression = unsigned(StageExpression::Grin);
        if (hum > 0) {
          look(0, -0.20f, 0.25f * hum);
          stageMouth(pose, 1.25f * hum);
        }
      }
      break;
    }
    case StageAction::Peek: {
      // Drop below the crop, look over its edge, then spring back to the mark.
      const float hide = ease(0.5f, 0.68f);
      const float peek = ease(1.3f, 1.54f) * (1 - ease(3.0f, 3.13f));
      const float pop = stageOvershoot((u - 3.4f) / 0.28f, 0.45f);
      dy = canvas.h * (0.048f * ease(0.0f, 0.5f) * (1 - hide)
                       + 1.17f * hide * (1 - pop) - 0.83f * peek);
      const float glance = peek * std::sin(tau * (u - 1.52f) / 1.70f);
      dx = canvas.w * 0.027f * glance;
      const float lean = (0.055f + 0.020f * ease(1.54f, 2.84f)) * peek;
      zoom += lean + 0.075f * pulse(3.42f, 3.67f, 3.73f, 4.35f);
      dy -= 0.030f * canvas.h * peek;
      pose.roll += 0.044f * pulse(3.55f, 3.93f, 4.5f, 5.1f);
      if (u >= 1.30f && u < 3.16f) look(0.62f * glance, -0.67f);
      if (u >= 3.20f && u < 4.80f) frame.face.expression = unsigned(StageExpression::Tehe);
      break;
    }
    case StageAction::Wave:
    case StageAction::RaiseHand: {
      if (!hand) return frame;
      const bool raised = action == StageAction::RaiseHand;
      const float end = stageDuration(action) * 0.001f;
      if (hand->layers[PropCover].pixels) {
        const float bust = ease(0.0f, 0.27f) * (1 - ease(end - 0.28f, end));
        zoom += 0.29f * bust;
        dy += 0.172f * canvas.h * bust;
      }
      const float greeting = pulse(0.09f, 0.50f, end - 0.70f, end - 0.26f);
      const float bob = pulse(0.05f, 0.30f, 0.38f, 0.85f);
      pose.roll -= 0.058f * greeting;
      pose.yaw += std::lround(13 * greeting);
      pose.lift -= 2.2f * bob;
      if (greeting > 0.05f) look(0.30f * greeting, 0, std::max(0.20f * greeting, blink(1.39f)));
      if (raised) {
        const float hop = pulse(0.23f, 0.43f, 0.51f, 0.88f);
        pose.lift -= 4.0f * hop;
        pose.pitch += std::lround(29 * hop);
        if (u >= 0.18f && u < end - (hand->layers[PropCover].pixels ? 0.55f : 0.80f)) {
          frame.face.expression = unsigned(StageExpression::Yay);
          stageMouth(pose, 0.72f * hop);
        }
      }
      break;
    }
    case StageAction::CloseUp: {
      const float leanIn = stageOvershoot((u - 0.7f) / 0.32f, 1.1f);
      const float release = 1 - ease(4.3f, 5.3f);
      const float hold = leanIn * release;
      const float tuck = ease(0, 0.45f) * (1 - ease(0.68f, 0.8f));
      zoom += 0.34f * hold * (1 + 0.09f * ease(1.0f, 4.3f)) - 0.044f * tuck;
      pose.roll += (0.13f * hold + 0.035f * ease(2.6f, 2.72f) * release);
      pose.pitch += std::lround(40 * tuck - 26 * hold);
      pose.yaw += std::lround(18 * hold);
      pose.stageTint = -std::lround((8 * ease(0.1f, 0.6f) + 11 * ease(0.7f, 0.95f)) * release);
      if (u >= 0.3f && u < 4.75f) {
        frame.face.expression = unsigned(StageExpression::Dark);
        look(0, -0.71f * ease(0.70f, 1.02f));
      }
      break;
    }
    case StageAction::Cry: {
      const float rise = stageOvershoot((u - 0.72f) / 0.22f, 1.15f);
      const float crying = rise * (1 - ease(4.1f, 4.43f));
      const float tense = ease(0.1f, 0.55f) * (1 - ease(0.72f, 0.87f));
      const auto hiccup = [u](float at) {
        return std::sin(3.1415927f * std::clamp((u - at) / 0.28f, 0.0f, 1.0f));
      };
      const float sob = tau * 0.90f * (u - 0.72f);
      zoom += 0.19f * crying - 0.038f * tense;
      pose.yaw += std::lround(31 * crying * std::sin(sob));
      pose.roll += 0.039f * crying * std::sin(sob + 0.9f);
      pose.pitch += std::lround(47 * tense - 38 * crying);
      dy -= canvas.h * (0.027f * crying * (0.8f + 0.2f * std::cos(sob)) +
                         0.016f * (hiccup(4.4f) + 0.75f * hiccup(4.82f)));
      if (u >= 0.04f && u < 5.15f) frame.face.expression = unsigned(StageExpression::Worried);
      if (u < 0.72f) {
        look(0, 0.67f * tense, 0.35f * tense);
      } else if (u < 4.10f) {
        pose.stageFace = StageFace::Cry;
        look(0, 0, 0.98f);
        pose.stageTears = std::lround(30 * pulse(0.74f, 0.94f, 3.98f, 4.10f));
        pose.stageTearPhase = uint8_t(((elapsed - 720U) % 560U) * 255U / 559U);
        pose.stageMouthFlex = std::lround(-8 * (1 - std::min(1.0f, rise)) + 5 * std::sin(sob * 2));
        stageMouth(pose, 3.6f + 1.3f * std::abs(std::sin(sob)));
      } else if (u < 5.15f) {
        const float breath = hiccup(4.4f) + 0.75f * hiccup(4.82f);
        look(0, 0, 0.82f * breath);
        stageMouth(pose, 0.75f * breath);
      }
      break;
    }
    case StageAction::Astonished: {
      const float shock = stageOvershoot((u - 0.4f) / 0.2f, 1.4f) * (1 - ease(2.55f, 3.24f));
      zoom += 0.23f * shock - 0.028f * ease(0.0f, 0.3f) * (1 - ease(0.39f, 0.46f));
      dy -= 0.025f * canvas.h * shock;
      dx += shock * (1 - 0.7f * ease(0.62f, 1.4f)) * 1.9f * std::sin(tau * 7.1f * u);
      pose.yaw = std::lround(pose.yaw * (1 - 0.85f * std::min(1.0f, shock)));
      pose.pitch -= std::lround(29 * shock);
      if (u < 3.06f) look(0, 0, std::max(blink(2.54f), blink(2.77f)));
      if (u >= 0.37f && u < 2.6f) {
        frame.face.expression = unsigned(StageExpression::Surprise);
        pose.stageFace = StageFace::Astonished;
        const float gasp = pulse(0.38f, 0.60f, 2.50f, 2.61f);
        const float tremor = std::sin(tau * 5.1f * u);
        pose.stageMouthFlex = std::lround(-12 * (1 - gasp) + 3.5f * tremor);
        stageMouth(pose, 3.86f + 0.76f * gasp + 0.24f * tremor);
      }
      break;
    }
    case StageAction::Rage: {
      const float swell = ease(0.30f, 1.55f) * (1 - ease(1.6f, 1.82f));
      const float shout = stageOvershoot((u - 1.60f) / 0.21f, 1.45f) * (1 - ease(3.0f, 3.56f));
      const float huff = ease(3.5f, 3.67f) * (1 - ease(3.94f, 4.19f));
      zoom += 0.29f * shout - 0.065f * swell;
      dx += (1.15f * swell + 2.1f * shout) * std::sin(tau * 7.6f * u);
      dy += canvas.h * (0.026f * swell - 0.029f * shout - 0.012f * huff);
      pose.pitch += std::lround(45 * swell - 27 * shout - 29 * huff);
      pose.roll += 0.051f * huff;
      pose.stageTint = std::lround(19 * ease(0.32f, 1.55f) * (1 - ease(3.04f, 3.66f)));
      if (u >= 0.06f && u < 4.08f) {
        const bool exhale = u >= 3.5f;
        const auto huffExpression = character == Character::Chiwa ? StageExpression::EyesShut : StageExpression::Scorn;
        frame.face.expression = unsigned(exhale ? huffExpression : StageExpression::Angry);
        pose.stageFace = exhale ? StageFace::Huff : StageFace::Clench;
        look(exhale ? 0.38f : 0.0f, 0.0f, exhale ? 0.97f * huff : 0.0f);
        if (u >= 1.58f && u < 2.98f) {
          const float open = pulse(1.58f, 1.81f, 2.81f, 2.98f);
          const float tremor = std::sin(tau * 4.3f * u);
          pose.stageFace = StageFace::Shout;
          pose.stageMouthFlex = std::lround(-14 * (1 - open) + 4 * tremor);
          stageMouth(pose, 3.9f + 0.76f * open + 0.23f * tremor);
        }
      }
      break;
    }
    default: break;
  }
  if (zoom != 1 || dx || dy) {
    const float x = canvas.w * 0.5f, y = canvas.h * 0.55f;
    frame.camera = {camera.scale * zoom, x + (camera.x - x) * zoom + dx,
                    y + (camera.y - y) * zoom + dy};
  }
  if (hand && stageUsesHand(action)) {
    frame.wave = stageHandFrame(action, u, authored.w ? authored : canvas, frame.camera, *hand);
  }
  return frame;
}

inline Rect combineDamage(Rect first, Rect second) {
  if (!first.w || !first.h) return second;
  if (!second.w || !second.h) return first;
  const int left = std::min(first.x, second.x), top = std::min(first.y, second.y);
  return {left, top, std::max(first.x + first.w, second.x + second.w) - left,
          std::max(first.y + first.h, second.y + second.h) - top};
}

inline Rect stageDamage(const RigScene& scene, Rect canvas, const StageFrame& previous,
                        const StageFrame& next, StageFaceArt previousArt, StageFaceArt nextArt) {
  if (!(previous.camera == next.camera)) return canvas;
  const auto& before = previous.face.rig;
  const auto& after = next.face.rig;
  Rect clip = motionDamage(scene, canvas, before, after, next.camera);
  clip = combineDamage(clip, stageFaceDamage(scene, canvas, before, next.camera, previousArt));
  clip = combineDamage(clip, stageFaceDamage(scene, canvas, after, next.camera, nextArt));
  clip = combineDamage(clip, waveDamage(canvas, previous.wave));
  clip = combineDamage(clip, waveDamage(canvas, next.wave));
  clip = combineDamage(clip, waveDamage(canvas, previous.secondHand));
  return combineDamage(clip, waveDamage(canvas, next.secondHand));
}

}  // namespace keshin2d
