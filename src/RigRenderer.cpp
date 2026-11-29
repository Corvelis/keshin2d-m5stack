#include "RigRenderer.h"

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

  Geometry(const RigScene& scene, RigPose pose)
      : pivotX(scene.pivotX()), pivotY(scene.pivotY()), sine(std::sin(pose.roll)), cosine(std::cos(pose.roll)),
        lift(pose.lift), sway(pose.sway) {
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
      out[col] = {x, y, col * u, v};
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

template <unsigned Flags>
struct Rasterizer {
  Rect clip;
  int stride, firstRow;
  uint16_t* output;
  uint8_t* stencil;
  const uint32_t* palette;
  const uint16_t* texture;
  unsigned width, height, overlay;
  bool linearSampling = false;

  uint16_t sampleFeature(unsigned texel, uint16_t background, uint8_t mask) const {
    const uint16_t index = texture[texel];
    if (!index) return background;
    const uint32_t sample = palette[index];
    unsigned alpha = sample >> 16;
    if constexpr (Flags & ClippedToFace) alpha = (alpha * mask + 16) >> 5;
    if constexpr (Flags & BrowOverlay) alpha = (alpha * overlay + 16) >> 5;
    if (alpha == 32) return uint16_t(sample);
    if (!alpha) return background;
    return blend(sample, background, alpha);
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

template <unsigned Flags>
void drawLayer(const RigLayer& layer, const Geometry& pose, const Rasterizer<Flags>& raster) {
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

unsigned variant(unsigned group, RigPose pose) {
  if (group == 1) return pose.mouth;
  const unsigned eye = (group == 3 || group == 5) && pose.leftEyes < kGazeCount + kBlinkCount
      ? pose.leftEyes : pose.eyes;
  if (group <= 3) return eye;
  if (eye < kGazeCount) return eye / kGazeColumns;
  return eye - kGazeCount + kGazeRows;
}

}  // namespace

Rect motionDamage(const RigScene& scene, Rect canvas, RigPose first, RigPose next) {
  const Geometry before(scene, first), after(scene, next);
  int left = canvas.w, top = canvas.h, right = 0, bottom = 0;
  for (unsigned i = 0; i < scene.layerCount(); ++i) {
    if (!scene.moves(i)) continue;
    const Rect box = scene.bounds(i);
    const unsigned motion = scene.motion(i);
    const Rect a = before.posedBounds(box, motion), b = after.posedBounds(box, motion);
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

void drawRig(const RigScene& scene, Rect canvas, Rect clip, uint16_t* output, uint8_t* stencil,
             const uint16_t* features, unsigned expression, unsigned browOverlay, RigPose pose,
             int firstBufferRow, uint16_t background) {
  const int clipBottom = clip.y + clip.h;
  for (int y = clip.y; y < clipBottom; ++y) {
    const size_t offset = (y - firstBufferRow) * canvas.w + clip.x;
    std::fill_n(output + offset, clip.w, background);
    std::memset(stencil + offset, 0, clip.w);
  }

  const Geometry geometry(scene, pose);
  for (unsigned i = 0; i < scene.layerCount(); ++i) {
    const RigLayer layer = scene.layer(i);
    const Rect support = geometry.posedBounds(scene.bounds(i), layer.motion);
    if ((layer.expressions & (1U << expression)) == 0 ||
        ((layer.flags & BrowOverlay) && browOverlay == 0) || !overlaps(support, clip)) continue;
    const auto* texture = layer.group ? scene.feature(layer, features, variant(layer.group, pose)) : layer.texture;
    const unsigned blendFlags = layer.flags & ~LinearSampling;
    const bool linear = layer.flags & LinearSampling;
    const auto draw = [&](auto flags) {
      constexpr unsigned mode = decltype(flags)::value;
      drawLayer(layer, geometry, Rasterizer<mode>{clip, canvas.w, firstBufferRow, output, stencil, scene.palette(),
                                                texture, layer.width, layer.height, browOverlay, linear});
    };
    using NoFlags = std::integral_constant<unsigned, 0>;
    switch (blendFlags) {
      case FaceStencil: draw(std::integral_constant<unsigned, FaceStencil>{}); break;
      case ClippedToFace: draw(std::integral_constant<unsigned, ClippedToFace>{}); break;
      case ClippedToFace | Multiply: draw(std::integral_constant<unsigned, ClippedToFace | Multiply>{}); break;
      case BrowOverlay: draw(std::integral_constant<unsigned, BrowOverlay>{}); break;
      default: draw(NoFlags{}); break;
    }
  }

  const int fade = canvas.h / 9;
  for (int y = clip.y; y < clipBottom; ++y) {
    const size_t offset = (y - firstBufferRow) * canvas.w + clip.x;
    const int fadeRow = y - (canvas.h - fade);
    const unsigned shade = fadeRow <= 0 ? 0U : std::lround(32.0f * std::pow(float(fadeRow) / (fade - 1), 1.5f));
    auto* bytes = reinterpret_cast<uint8_t*>(output + offset);
    for (int x = 0; x < clip.w; ++x) {
      const uint16_t rgb = shade ? blend(background, output[offset + x], shade) : output[offset + x];
      bytes[2 * x] = rgb >> 8;
      bytes[2 * x + 1] = rgb;
    }
  }
}

Rect eyeDamage(const RigScene& scene, Rect canvas, RigPose pose) {
  const Geometry geometry(scene, pose);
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
