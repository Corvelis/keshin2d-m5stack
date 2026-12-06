#include "RigRenderer.h"

#include <array>
#include <cmath>
#include <type_traits>

#if defined(__XTENSA__) && !defined(__clang__)
#pragma GCC optimize("O3")
#endif

namespace keshin2d {
namespace {

constexpr uint32_t kColorLanes = 0x07e0f81f;
constexpr uint32_t kColorRound = (16U << 21) | (16U << 11) | 16U;
constexpr int kTextureUnit = 4096;

uint32_t lanes(uint16_t color) {
  return (color | (uint32_t(color) << 16)) & kColorLanes;
}

uint16_t blend(uint16_t source, uint16_t dest, unsigned alpha) {
  const uint32_t mix = ((lanes(source) * alpha + lanes(dest) * (32 - alpha) + kColorRound) >> 5) & kColorLanes;
  return uint16_t(mix | (mix >> 16));
}

uint16_t multiply(uint16_t color, uint16_t dest, unsigned alpha) {
  const unsigned shade = blend(color, 0xffff, alpha);
  const unsigned red = ((shade >> 11) * (dest >> 11) + 15) / 31;
  const unsigned green = (((shade >> 5) & 63) * ((dest >> 5) & 63) + 31) / 63;
  const unsigned blue = ((shade & 31) * (dest & 31) + 15) / 31;
  return (red << 11) | (green << 5) | blue;
}

struct Vertex {
  float x, y, u, v;
};

struct Geometry {
  unsigned samples[4];
  int weights[4];
  float pivotX, pivotY, sine, cosine, lift, sway;
  RigTransform transform;

  Geometry(const RigScene& scene, RigPose pose, RigTransform view)
      : pivotX(scene.pivotX()), pivotY(scene.pivotY()), sine(std::sin(pose.roll)), cosine(std::cos(pose.roll)),
        lift(pose.lift), sway(pose.sway), transform(view) {
    const int x = (std::clamp(pose.yaw, -kHeadPoseLimit, kHeadPoseLimit) + kHeadPoseLimit) * 2;
    const int y = (std::clamp(pose.pitch, -kHeadPoseLimit, kHeadPoseLimit) + kHeadPoseLimit) * 2;
    const int col = std::min(x / 256, int(kPoseSide) - 2);
    const int row = std::min(y / 256, int(kPoseSide) - 2);
    const int u = x - col * 256, v = y - row * 256;
    samples[0] = row * kPoseSide + col;
    samples[1] = samples[0] + 1;
    samples[2] = samples[0] + kPoseSide;
    samples[3] = samples[2] + 1;
    weights[0] = (256 - u) * (256 - v);
    weights[1] = u * (256 - v);
    weights[2] = (256 - u) * v;
    weights[3] = u * v;
  }

  Rect posedBounds(Rect box, unsigned motion) const {
    if (motion == FixedPart) return box;
    const float swing = motion == HeadPart ? 0.0f : std::abs(sway);
    if (sine == 0 && lift == 0 && swing == 0) return box;
    const float w = box.w * 0.5f + swing, h = box.h * 0.5f;
    const float x = box.x + box.w * 0.5f - pivotX, y = box.y + h - pivotY;
    const float cx = pivotX + x * cosine - y * sine;
    const float cy = pivotY + x * sine + y * cosine + lift;
    const float halfWidth = w * std::abs(cosine) + h * std::abs(sine);
    const float halfHeight = w * std::abs(sine) + h * std::abs(cosine);
    const int left = std::floor(cx - halfWidth), top = std::floor(cy - halfHeight);
    const int right = int(std::ceil(cx + halfWidth)), bottom = int(std::ceil(cy + halfHeight));
    if (motion != AnchoredPart) return {left, top, right - left, bottom - top};
    // Anchored vertices can land between the fixed and transformed bounds.
    const int padding = std::ceil(swing);
    const int x0 = std::min(left, box.x - padding), y0 = std::min(top, box.y);
    return {x0, y0, std::max(right, box.x + box.w + padding) - x0,
            std::max(bottom, box.y + box.h) - y0};
  }

  Rect coverage(Rect box, unsigned motion) const {
    box = posedBounds(box, motion);
    if (transform.scale == 1 && transform.x == 0 && transform.y == 0) return box;
    const int left = std::floor(box.x * transform.scale + transform.x);
    const int top = std::floor(box.y * transform.scale + transform.y);
    const int right = std::ceil((box.x + box.w) * transform.scale + transform.x);
    const int bottom = std::ceil((box.y + box.h) * transform.scale + transform.y);
    return {left, top, right - left, bottom - top};
  }

  void row(const RigLayer& layer, unsigned r, Vertex* out) const {
    const size_t stride = layer.vertices() * 2;
    const size_t offset = r * layer.columns * 2;
    // Neutral vertices are stored at 1/16 pixel. Authored poses give
    // signed subpixel offsets, which are blended before rasterization.
    const int16_t* rest = layer.points + offset;
    const auto* poses = reinterpret_cast<const int8_t*>(layer.points + stride);
    const int8_t* a = poses + stride * samples[0] + offset;
    const int8_t* b = poses + stride * samples[1] + offset;
    const int8_t* c = poses + stride * samples[2] + offset;
    const int8_t* d = poses + stride * samples[3] + offset;
    const auto* anchors = reinterpret_cast<const uint8_t*>(poses + stride * kPoseSamples + offset);
    const auto coordinate = [&](unsigned i) {
      const int position = int(a[i]) * weights[0] + int(b[i]) * weights[1] +
                           int(c[i]) * weights[2] + int(d[i]) * weights[3];
      return rest[i] * (1.0f / 16) + position * (kDisplacementStep / (65536.0f * 16));
    };
    const float u = float(layer.width) / (layer.columns - 1);
    const float rowPosition = float(r) / (layer.rows - 1);
    const float v = float(layer.height) * rowPosition;
    float swing = 0;
    if (layer.motion == RearHair) swing = sway * rowPosition * rowPosition;
    if (layer.motion == HairTuft) swing = sway * (1 - rowPosition) * 0.65f;
    if (layer.motion == Earring) swing = sway * rowPosition * 0.20f;
    for (unsigned col = 0; col < layer.columns; ++col) {
      float x = coordinate(2 * col);
      float y = coordinate(2 * col + 1);
      if (layer.motion == AnchoredPart) {
        const float follow = anchors[2 * col] / 255.0f;
        const float drag = sway * int8_t(anchors[2 * col + 1]) / 127.0f;
        const float dx = x - pivotX, dy = y - pivotY;
        x += drag + follow * (dx * (cosine - 1) - dy * sine);
        y += follow * (dx * sine + dy * (cosine - 1) + lift);
      } else if (layer.motion != FixedPart && (sine != 0 || lift != 0 || swing != 0)) {
        const float dx = x + swing - pivotX, dy = y - pivotY;
        x = pivotX + dx * cosine - dy * sine;
        y = pivotY + dx * sine + dy * cosine + lift;
      }
      out[col] = {x * transform.scale + transform.x, y * transform.scale + transform.y, col * u, v};
    }
  }
};

int firstSample(float position) {
  // The triangle covers samples at (x + 0.5, y + 0.5). A shared edge belongs
  // to just one triangle, including where two translucent parts overlap.
  const float offset = position - 0.5f;
  const int integer = static_cast<int>(offset);
  return integer + (integer < offset);
}

template <unsigned Flags, bool RelaxMouth = false>
struct Rasterizer {
  Rect clip;
  int stride, firstRow;
  uint16_t* output;
  uint8_t* stencil;
  const uint32_t* palette;
  const uint16_t* texture;
  unsigned width, height, overlay;
  const uint16_t* smallerMouth = nullptr;
  unsigned mouthRelax = 0;
  bool linearSampling = false;

  uint16_t sampleFeature(unsigned texel, uint16_t background, uint8_t mask) const {
    const auto composite = [&](uint16_t index) {
      if (!index) return background;
      const uint32_t sample = palette[index];
      unsigned alpha = sample >> 16;
      if constexpr (Flags & ClippedToFace) alpha = (alpha * mask + 16) >> 5;
      if constexpr (Flags & BrowOverlay) alpha = (alpha * overlay + 16) >> 5;
      if (alpha == 32) return uint16_t(sample);
      if (!alpha) return background;
      return blend(sample, background, alpha);
    };
    const uint16_t current = composite(texture[texel]);
    if constexpr (RelaxMouth) return blend(composite(smallerMouth[texel]), current, mouthRelax);
    return current;
  }

  uint16_t filterFeature(int u, int v, uint16_t background, uint8_t mask) const {
    const int x = std::clamp(u - kTextureUnit / 2, 0, (int(width) - 1) * kTextureUnit);
    const int y = std::clamp(v - kTextureUnit / 2, 0, (int(height) - 1) * kTextureUnit);
    const unsigned wx = ((x & (kTextureUnit - 1)) + 64) >> 7;
    const unsigned wy = ((y & (kTextureUnit - 1)) + 64) >> 7;
    const unsigned texel = (y >> 12) * width + (x >> 12);
    // Composite each tap against the same pixel to keep translucent edges clean.
    const auto row = [&](unsigned start) {
      const uint16_t left = sampleFeature(start, background, mask);
      return wx ? blend(sampleFeature(start + 1, background, mask), left, wx) : left;
    };
    const uint16_t top = row(texel);
    return wy ? blend(row(texel + width), top, wy) : top;
  }

  void span(int y, int x, int end, int u, int v, int du, int dv) const {
    const int offset = (y - firstRow) * stride + x;
    uint16_t* pixel = output + offset;
    uint8_t* mask = stencil + offset;
    if constexpr (!(Flags & (FaceStencil | Multiply))) {
      if (linearSampling) {
        for (; x < end; ++x, ++pixel, ++mask, u += du, v += dv)
          *pixel = filterFeature(u, v, *pixel, *mask);
        return;
      }
    }
    for (; x < end; ++x, ++pixel, ++mask, u += du, v += dv) {
      const int tx = std::clamp(u >> 12, 0, int(width) - 1);
      const int ty = std::clamp(v >> 12, 0, int(height) - 1);
      const unsigned texel = ty * width + tx;
      const uint16_t index = texture[texel];
      if constexpr (RelaxMouth) {
        const uint16_t smaller = smallerMouth[texel];
        if (index == 0 && smaller == 0) continue;
        const auto composite = [&](uint16_t color) {
          const uint32_t sample = palette[color];
          return blend(sample, *pixel, ((sample >> 16) * *mask + 16) >> 5);
        };
        *pixel = blend(composite(smaller), composite(index), mouthRelax);
        continue;
      }
      if (index == 0) continue;
      const uint32_t sample = palette[index];
      unsigned alpha = sample >> 16;
      if constexpr (Flags & FaceStencil) *mask = std::max(*mask, uint8_t(alpha));
      if constexpr (Flags & ClippedToFace) alpha = (alpha * *mask + 16) >> 5;
      if constexpr (Flags & BrowOverlay) alpha = (alpha * overlay + 16) >> 5;
      if constexpr (Flags & Multiply) {
        *pixel = multiply(sample, *pixel, alpha);
      } else if (alpha == 32) {
        *pixel = sample;
      } else if (alpha != 0) {
        *pixel = blend(sample, *pixel, alpha);
      }
    }
  }

  void triangle(Vertex a, Vertex b, Vertex c) const {
    if (b.y < a.y) std::swap(a, b);
    if (c.y < b.y) std::swap(b, c);
    if (b.y < a.y) std::swap(a, b);
    const int start = std::max(clip.y, firstSample(a.y));
    const int end = std::min(clip.y + clip.h, firstSample(c.y));
    if (start >= end) return;

    const float bx = b.x - a.x, by = b.y - a.y, cx = c.x - a.x, cy = c.y - a.y;
    const float area = bx * cy - cx * by;
    if (std::abs(area) < 1e-5f) return;
    const float scale = kTextureUnit / area;
    const float du = ((b.u - a.u) * cy - (c.u - a.u) * by) * scale;
    const float dv = ((b.v - a.v) * cy - (c.v - a.v) * by) * scale;
    const float uy = (bx * (c.u - a.u) - cx * (b.u - a.u)) * scale;
    const float vy = (bx * (c.v - a.v) - cx * (b.v - a.v)) * scale;
    const int duStep = static_cast<int>(du), dvStep = static_cast<int>(dv);
    const float longEdge = cx / cy;

    const auto rows = [&](Vertex first, Vertex last, int from, int until) {
      if (from >= until) return;
      const float shortEdge = (last.x - first.x) / (last.y - first.y);
      for (int y = from; y < until; ++y) {
        const float yCenter = y + 0.5f;
        const float dy = yCenter - a.y;
        const float xA = a.x + dy * longEdge;
        const float xB = first.x + (yCenter - first.y) * shortEdge;
        const int first = firstSample(std::min(xA, xB));
        const int x = std::max(clip.x, first);
        const int right = std::min(clip.x + clip.w, firstSample(std::max(xA, xB)));
        if (x >= right) continue;
        const float dx = (first + 0.5f) - a.x;
        const int u = static_cast<int>(a.u * kTextureUnit + du * dx + uy * dy) + (x - first) * duStep;
        const int v = static_cast<int>(a.v * kTextureUnit + dv * dx + vy * dy) + (x - first) * dvStep;
        span(y, x, right, u, v, duStep, dvStep);
      }
    };
    const int middle = std::clamp(firstSample(b.y), start, end);
    rows(a, b, start, middle);
    rows(b, c, middle, end);
  }
};

template <unsigned Flags, bool RelaxMouth>
void drawLayer(const RigLayer& layer, const Geometry& pose, const Rasterizer<Flags, RelaxMouth>& raster) {
  Vertex vertices[2][kMaxRigColumns];
  pose.row(layer, 0, vertices[0]);
  for (unsigned row = 1; row < layer.rows; ++row) {
    const auto* top = vertices[(row - 1) & 1];
    auto* bottom = vertices[row & 1];
    pose.row(layer, row, bottom);
    for (unsigned col = 0; col + 1 < layer.columns; ++col) {
      const float low = std::min({top[col].y, top[col + 1].y, bottom[col].y, bottom[col + 1].y});
      const float high = std::max({top[col].y, top[col + 1].y, bottom[col].y, bottom[col + 1].y});
      if (low >= raster.clip.y + raster.clip.h || high < raster.clip.y + 0.5f) continue;
      raster.triangle(top[col], top[col + 1], bottom[col]);
      raster.triangle(top[col + 1], bottom[col + 1], bottom[col]);
    }
  }
}

bool overlaps(Rect first, Rect second) {
  return first.x < second.x + second.w && second.x < first.x + first.w &&
         first.y < second.y + second.h && second.y < first.y + first.h;
}

std::array<Vertex, 4> stageQuad(const RigLayer& layer, const Geometry& geometry,
                                const StagePart& part, float flex, float mouthHinge) {
  // Follow the base feature's local axes. Art that extends beyond the normal
  // lip rectangle still stays attached when the head turns.
  Vertex top[kMaxRigColumns], bottom[kMaxRigColumns];
  geometry.row(layer, 0, top);
  geometry.row(layer, layer.rows - 1, bottom);
  const unsigned mid = layer.columns / 2, lo = mid - 1, hi = std::min(mid + 1, layer.columns - 1);
  const auto* restTop = layer.points;
  const auto* restBottom = restTop + 2 * layer.columns * (layer.rows - 1);
  const auto restAverage = [&](unsigned i) { return (restTop[i] + restBottom[i]) / 32.0f; };
  const float x0 = restAverage(2 * mid), y0 = restAverage(2 * mid + 1);
  const float ux = restAverage(2 * hi) - restAverage(2 * lo);
  const float uy = restAverage(2 * hi + 1) - restAverage(2 * lo + 1);
  const float vx = (restBottom[2 * mid] - restTop[2 * mid]) / 16.0f;
  const float vy = (restBottom[2 * mid + 1] - restTop[2 * mid + 1]) / 16.0f;
  const float determinant = ux * vy - uy * vx;
  if (std::abs(determinant) < 0.001f) return {};
  const float inverse = 1 / determinant;
  const float cx = (top[mid].x + bottom[mid].x) * 0.5f;
  const float cy = (top[mid].y + bottom[mid].y) * 0.5f;
  const float bx = (top[hi].x + bottom[hi].x - top[lo].x - bottom[lo].x) * 0.5f;
  const float by = (top[hi].y + bottom[hi].y - top[lo].y - bottom[lo].y) * 0.5f;
  const float dx = bottom[mid].x - top[mid].x, dy = bottom[mid].y - top[mid].y;
  const auto point = [&](float x, float y, float u, float v) {
    x += part.x - x0;
    y += part.y - y0 + (y - part.spanY * mouthHinge) * flex;
    const float a = (x * vy - y * vx) * inverse;
    const float b = (y * ux - x * uy) * inverse;
    return Vertex{cx + bx * a + dx * b, cy + by * a + dy * b, u, v};
  };
  return {point(0, 0, 0, 0), point(part.spanX, 0, part.width, 0),
          point(0, part.spanY, 0, part.height), point(part.spanX, part.spanY, part.width, part.height)};
}

Rect stageQuadBounds(const std::array<Vertex, 4>& quad) {
  const auto [a, b, c, d] = quad;
  const int left = std::floor(std::min({a.x, b.x, c.x, d.x}));
  const int top = std::floor(std::min({a.y, b.y, c.y, d.y}));
  const int right = std::ceil(std::max({a.x, b.x, c.x, d.x}));
  const int bottom = std::ceil(std::max({a.y, b.y, c.y, d.y}));
  return {left, top, right - left, bottom - top};
}

std::array<Vertex, 4> posedStagePart(const RigLayer& layer, const Geometry& geometry,
                                     StageFaceArt art, StagePart part, RigPose pose) {
  const float flex = layer.group == 1 ? pose.stageMouthFlex / 64.0f : 0.0f;
  // The painted cartoon shout overlaps the chin. Keep its bottom edge down
  // while the opening changes, so the chin line does not flash through.
  return stageQuad(layer, geometry, part, flex, art.mouthOutsideFace() ? 0.88f : 0.24f);
}

void shadeStageFace(Rect clip, Rect face, int tint, int stride, int firstRow,
                    uint16_t* output, const uint8_t* stencil) {
  const int amount = std::abs(tint);
  const uint16_t color = tint > 0 ? 0xf34b : 0x296b;
  const int left = std::max(clip.x, face.x), right = std::min(clip.x + clip.w, face.x + face.w);
  const int top = std::max(clip.y, face.y), bottom = std::min(clip.y + clip.h, face.y + face.h);
  if (left >= right || top >= bottom) return;
  const int gradient = std::max(1, face.h * 2 / 3);
  for (int y = top; y < bottom; ++y) {
    const int distance = tint > 0 ? y - face.y : face.y + face.h - y;
    const int alpha = std::clamp((distance - face.h / 4) * amount / gradient, 0, amount);
    if (!alpha) continue;
    const int base = (y - firstRow) * stride;
    for (int x = left; x < right; ++x) {
      const auto opacity = (stencil[base + x] * alpha + 16) >> 5;
      if (opacity) output[base + x] = blend(color, output[base + x], opacity);
    }
  }
}

void drawStageTear(const RigLayer& eye, const Geometry& geometry, Rect clip, unsigned opacity, uint8_t phase,
                   int stride, int firstRow, uint16_t* output, const uint8_t* stencil) {
  Vertex edge[kMaxRigColumns];
  geometry.row(eye, eye.rows - 1, edge);
  const auto outer = edge[eye.group == 2 ? 0 : eye.columns - 1];
  const auto middle = edge[eye.columns / 2];
  const float size = eye.height * geometry.transform.scale;
  const float x0 = 0.66f * middle.x + 0.34f * outer.x;
  const float y0 = 0.66f * middle.y + 0.34f * outer.y - 0.34f * size;
  const float length = 0.55f * size * (0.72f + 0.28f * opacity / 32);
  const float drift = (outer.x - middle.x) * 0.13f;
  const float radius = std::clamp(0.062f * size, 1.2f, 3.4f);
  const float flowing = uint8_t(phase + (eye.group == 2 ? 0 : 83)) / 255.0f;
  const int bottom = std::min(clip.y + clip.h, int(std::ceil(y0 + length)));
  for (int y = std::max(clip.y, int(std::floor(y0))); y < bottom; ++y) {
    const float t = std::clamp((y + 0.5f - y0) / length, 0.0f, 1.0f);
    const float x = x0 + drift * t * t;
    const float w = radius * std::min({1.0f, t * 13 + 0.3f, (1 - t) * 9});
    const float highlight = std::max(0.0f, 1.0f - 7.0f * std::abs(t - flowing));
    const uint16_t water = blend(0xe7ff, 0x7d9f, std::lround(25 * highlight));
    const int first = std::max(clip.x, int(std::floor(x - w)));
    const int last = std::min(clip.x + clip.w, int(std::ceil(x + w)));
    const int base = (y - firstRow) * stride;
    for (int col = first; col < last; ++col) {
      const float delta = col + 0.5f - x;
      const float edgeCoverage = std::clamp(w + 0.6f - std::abs(delta), 0.0f, 1.0f);
      const unsigned alpha = std::lround(stencil[base + col] * opacity * edgeCoverage / 32);
      if (alpha) output[base + col] = blend(delta < -0.18f * radius ? 0xe7ff : water,
                                             output[base + col], alpha);
    }
  }
}

std::array<Vertex, 4> waveQuad(const WaveFrame& wave, const WaveTexture& layer, unsigned part) {
  float x = wave.x, y = wave.y, angle = wave.elbow;
  if (part == PropCover) {
    x = wave.coverX;
    y = wave.coverY;
    angle = 0;
  } else if (part == Palm) {
    const float s = std::sin(angle), c = std::cos(angle);
    const auto& hand = *wave.hand;
    x += (hand.wristX * c - hand.wristY * s) * wave.scale;
    y += (hand.wristX * s + hand.wristY * c) * wave.scale;
    angle += wave.wrist;
  }
  const float s = std::sin(angle) * wave.scale, c = std::cos(angle) * wave.scale;
  const auto point = [&](float u, float v) {
    const float dx = layer.x + u, dy = layer.y + v;
    return Vertex{x + dx * c - dy * s, y + dx * s + dy * c, u, v};
  };
  return {point(0, 0), point(layer.width, 0), point(0, layer.height),
          point(layer.width, layer.height)};
}

unsigned variant(unsigned group, RigPose pose) {
  if (group == 1) return pose.mouth;
  const unsigned eye = (group == 3 || group == 5) && pose.leftEyes < kGazeCount + kBlinkCount
      ? pose.leftEyes : pose.eyes;
  if (group <= 3) return eye;
  if (eye < kGazeCount) return eye / kGazeColumns;
  return eye - kGazeCount + kGazeRows;
}

}  // namespace

Rect motionDamage(const RigScene& scene, Rect canvas, RigPose first, RigPose next, RigTransform transform) {
  const Geometry before(scene, first, transform), after(scene, next, transform);
  int left = canvas.w, top = canvas.h, right = 0, bottom = 0;
  for (unsigned i = 0; i < scene.layerCount(); ++i) {
    if (!scene.moves(i)) continue;
    const Rect box = scene.bounds(i);
    const unsigned motion = scene.motion(i);
    const Rect a = before.coverage(box, motion), b = after.coverage(box, motion);
    left = std::min({left, a.x, b.x});
    top = std::min({top, a.y, b.y});
    right = std::max({right, a.x + a.w, b.x + b.w});
    bottom = std::max({bottom, a.y + a.h, b.y + b.h});
  }
  left = std::max(0, (left - 1) & ~1);
  top = std::max(0, (top - 1) & ~1);
  right = std::min(canvas.w, (right + 2) & ~1);
  bottom = std::min(canvas.h, (bottom + 2) & ~1);
  return {left, top, std::max(0, right - left), std::max(0, bottom - top)};
}

Rect waveDamage(Rect canvas, const WaveFrame& wave) {
  if (!wave.hand) return {};
  float left = canvas.w, top = canvas.h, right = 0, bottom = 0;
  for (unsigned i = 0; i < WaveLayerCount; ++i) {
    const auto& layer = wave.hand->layers[i];
    if (!layer.pixels || (i == PropCover && !wave.coverOpacity)) continue;
    for (const auto& p : waveQuad(wave, layer, i)) {
      left = std::min(left, p.x);
      top = std::min(top, p.y);
      right = std::max(right, p.x);
      bottom = std::max(bottom, p.y);
    }
  }
  const int x = std::max(0, (int(std::floor(left)) - 1) & ~1);
  const int y = std::max(0, (int(std::floor(top)) - 1) & ~1);
  const int endX = std::min(canvas.w, (int(std::ceil(right)) + 2) & ~1);
  const int endY = std::min(canvas.h, (int(std::ceil(bottom)) + 2) & ~1);
  return {x, y, std::max(0, endX - x), std::max(0, endY - y)};
}

Rect stageFaceDamage(const RigScene& scene, Rect canvas, RigPose pose, RigTransform transform,
                     StageFaceArt art) {
  if (!art.record) return {};
  const Geometry geometry(scene, pose, transform);
  int left = canvas.w, top = canvas.h, right = 0, bottom = 0;
  for (unsigned i = 0; i < scene.layerCount(); ++i) {
    const RigLayer layer = scene.layer(i);
    const StagePart part = art.part(layer.group);
    if (!part.pixels) continue;
    const Rect box = stageQuadBounds(posedStagePart(layer, geometry, art, part, pose));
    left = std::min(left, box.x);
    top = std::min(top, box.y);
    right = std::max(right, box.x + box.w);
    bottom = std::max(bottom, box.y + box.h);
  }
  const int x = std::max(0, (left - 1) & ~1), y = std::max(0, (top - 1) & ~1);
  const int endX = std::min(canvas.w, (right + 2) & ~1);
  const int endY = std::min(canvas.h, (bottom + 2) & ~1);
  return {x, y, std::max(0, endX - x), std::max(0, endY - y)};
}

void drawRig(const RigScene& scene, Rect canvas, Rect clip, uint16_t* output, uint8_t* stencil,
             const uint16_t* features, unsigned expression, unsigned browOverlay, RigPose pose,
             int firstBufferRow, uint16_t background, RigTransform transform, const WaveFrame& wave,
             StageFaceArt stage, const WaveFrame& secondHand, const uint32_t* hairPalette,
             unsigned formLight) {
  const int clipBottom = clip.y + clip.h;
  for (int y = clip.y; y < clipBottom; ++y) {
    const size_t offset = (y - firstBufferRow) * canvas.w + clip.x;
    std::fill_n(output + offset, clip.w, background);
    std::memset(stencil + offset, 0, clip.w);
  }

  const Geometry geometry(scene, pose, transform);
  unsigned tearLayers[] = {scene.layerCount(), scene.layerCount()};
  const bool addTears = pose.stageTears && (!stage.record || !stage.hasPaintedTears());
  for (unsigned i = 0; i < scene.layerCount(); ++i) {
    const RigLayer layer = scene.layer(i);
    if (!(layer.expressions & (1U << expression))) continue;
    if ((layer.flags & HairOverlay) && !hairPalette) continue;
    if (addTears && (layer.group == 2 || layer.group == 3))
      tearLayers[layer.group - 2] = i;
    if (const StagePart part = stage.part(layer.group); part.pixels) {
      const unsigned overlay = stage.browOpacity();
      if ((layer.flags & BrowOverlay) && !overlay) continue;
      const auto quad = posedStagePart(layer, geometry, stage, part, pose);
      if (!overlaps(stageQuadBounds(quad), clip)) continue;
      const auto draw = [&](auto flags) {
        const Rasterizer<decltype(flags)::value> raster{clip, canvas.w, firstBufferRow, output, stencil,
            stage.palette, part.pixels, part.width, part.height, overlay, nullptr, 0, true};
        raster.triangle(quad[0], quad[1], quad[2]);
        raster.triangle(quad[1], quad[3], quad[2]);
      };
      if (layer.flags & BrowOverlay) draw(std::integral_constant<unsigned, BrowOverlay>{});
      else if ((layer.flags & ClippedToFace) && !stage.mouthOutsideFace())
        draw(std::integral_constant<unsigned, ClippedToFace>{});
      else draw(std::integral_constant<unsigned, 0>{});
      continue;
    }
    const Rect support = geometry.coverage(scene.bounds(i), layer.motion);
    if (((layer.flags & BrowOverlay) && browOverlay == 0) || !overlaps(support, clip)) continue;
    const auto* texture = layer.group ? scene.feature(layer, features, variant(layer.group, pose)) : layer.texture;
    const unsigned blendFlags = layer.flags & ~(LinearSampling | HairTint | HairOverlay);
    const bool linear = (layer.flags & LinearSampling) != 0;
    const auto* palette = hairPalette && (layer.flags & HairTint) ? hairPalette : scene.palette();
    if (layer.group == 1 && blendFlags == ClippedToFace && pose.mouthRelax &&
        pose.mouth > 0 && pose.mouth <= kMouthCount) {
      drawLayer(layer, geometry, Rasterizer<ClippedToFace, true>{
          clip, canvas.w, firstBufferRow, output, stencil, palette, texture, layer.width,
          layer.height, browOverlay, scene.feature(layer, features, pose.mouth - 1),
          std::min<unsigned>(pose.mouthRelax, 32), linear});
      continue;
    }
    const auto draw = [&](auto flags) {
      constexpr unsigned mode = decltype(flags)::value;
      drawLayer(layer, geometry, Rasterizer<mode>{clip, canvas.w, firstBufferRow, output, stencil, palette,
                                                texture, layer.width, layer.height, browOverlay, nullptr, 0, linear});
    };
    using NoFlags = std::integral_constant<unsigned, 0>;
    switch (blendFlags) {
      case FaceStencil: draw(std::integral_constant<unsigned, FaceStencil>{}); break;
      case ClippedToFace: draw(std::integral_constant<unsigned, ClippedToFace>{}); break;
      case ClippedToFace | Multiply: draw(std::integral_constant<unsigned, ClippedToFace | Multiply>{}); break;
      case BrowOverlay: draw(std::integral_constant<unsigned, BrowOverlay>{}); break;
      default: draw(NoFlags{}); break;
    }
    if (pose.stageTint && blendFlags == FaceStencil)
      shadeStageFace(clip, support, pose.stageTint, canvas.w, firstBufferRow, output, stencil);
  }
  for (const auto i : tearLayers) {
    if (i < scene.layerCount())
      drawStageTear(scene.layer(i), geometry, clip, pose.stageTears, pose.stageTearPhase,
                    canvas.w, firstBufferRow, output, stencil);
  }

  const auto drawHand = [&](const WaveFrame& frame) {
    if (!frame.hand) return;
    const auto drawOverlay = [&](unsigned i, auto flags) {
      const auto& layer = frame.hand->layers[i];
      if (!layer.pixels) return;
      const auto quad = waveQuad(frame, layer, i);
      const Rasterizer<decltype(flags)::value> draw{clip, canvas.w, firstBufferRow, output, stencil,
          frame.hand->palette, layer.pixels, unsigned(layer.width), unsigned(layer.height),
          frame.coverOpacity, nullptr, 0, true};
      draw.triangle(quad[0], quad[1], quad[2]);
      draw.triangle(quad[1], quad[3], quad[2]);
    };
    // The cover uses the same opacity weighting as the brow highlight layer.
    if (frame.coverOpacity) drawOverlay(PropCover, std::integral_constant<unsigned, BrowOverlay>{});
    for (unsigned i = SleeveBack; i <= Cuff; ++i)
      drawOverlay(i, std::integral_constant<unsigned, 0>{});
  };
  drawHand(wave);
  drawHand(secondHand);

  const int fade = canvas.h / 9;
  for (int y = clip.y; y < clipBottom; ++y) {
    const size_t offset = (y - firstBufferRow) * canvas.w + clip.x;
    const int fadeRow = y - (canvas.h - fade);
    const unsigned shade = fadeRow <= 0 ? 0U : std::lround(32.0f * std::pow(float(fadeRow) / (fade - 1), 1.5f));
    auto* bytes = reinterpret_cast<uint8_t*>(output + offset);
    for (int x = 0; x < clip.w; ++x) {
      auto rgb = output[offset + x];
      if (formLight && rgb != background) rgb = blend(0xffdf, rgb, formLight);
      if (shade) rgb = blend(background, rgb, shade);
      bytes[2 * x] = rgb >> 8;
      bytes[2 * x + 1] = rgb;
    }
  }
}

Rect eyeDamage(const RigScene& scene, Rect canvas, RigPose pose, RigTransform transform) {
  const Geometry geometry(scene, pose, transform);
  float left = canvas.w, top = canvas.h, right = 0, bottom = 0;
  for (unsigned i = 0; i < scene.layerCount(); ++i) {
    const RigLayer layer = scene.layer(i);
    if (layer.group < 2) continue;
    Vertex vertices[kMaxRigColumns];
    for (unsigned row = 0; row < layer.rows; ++row) {
      geometry.row(layer, row, vertices);
      for (unsigned col = 0; col < layer.columns; ++col) {
        const auto p = vertices[col];
        left = std::min(left, p.x);
        right = std::max(right, p.x);
        top = std::min(top, p.y);
        bottom = std::max(bottom, p.y);
      }
    }
  }
  const int x = std::max(0, (int(std::floor(left)) - 1) & ~1);
  const int y = std::max(0, (int(std::floor(top)) - 1) & ~1);
  const int endX = std::min(canvas.w, (int(std::ceil(right)) + 2) & ~1);
  const int endY = std::min(canvas.h, (int(std::ceil(bottom)) + 2) & ~1);
  return {x, y, std::max(0, endX - x), std::max(0, endY - y)};
}

}  // namespace keshin2d
