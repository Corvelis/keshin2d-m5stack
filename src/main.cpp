#include <Arduino.h>
#include <M5Unified.h>
#include <algorithm>
#include <cstring>
#include <iterator>
#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <esp32s3/rom/miniz.h>
#include <freertos/semphr.h>

#include "AssetPack.h"
#include "DemoMotion.h"
#include "LiveMotion.h"
#include "RearTouch.h"
#include "RigRenderer.h"
#include "StageAction.h"

#if STACKCHAN_DEVICE_STOPWATCH
#define KESHIN2D_BOARD_ASSET "stopwatch_bin"
#else
#define KESHIN2D_BOARD_ASSET "cores3_bin"
#endif
extern const uint8_t chiwaStart[] asm("_binary_assets_chiwa_" KESHIN2D_BOARD_ASSET "_start");
extern const uint8_t chiwaEnd[] asm("_binary_assets_chiwa_" KESHIN2D_BOARD_ASSET "_end");
extern const uint8_t airoguStart[] asm("_binary_assets_airogu_airogu_" KESHIN2D_BOARD_ASSET "_start");
extern const uint8_t airoguEnd[] asm("_binary_assets_airogu_airogu_" KESHIN2D_BOARD_ASSET "_end");
extern const uint8_t stageStart[] asm("_binary_assets_stage_stage_" KESHIN2D_BOARD_ASSET "_start");
extern const uint8_t stageEnd[] asm("_binary_assets_stage_stage_" KESHIN2D_BOARD_ASSET "_end");
extern const uint8_t waveStart[] asm("_binary_assets_stage_wave_" KESHIN2D_BOARD_ASSET "_start");
extern const uint8_t waveEnd[] asm("_binary_assets_stage_wave_" KESHIN2D_BOARD_ASSET "_end");
#undef KESHIN2D_BOARD_ASSET

namespace {
using namespace keshin2d;

struct CharacterAssets {
  const char* name;
  const uint8_t* start;
  const uint8_t* end;
  TouchMotion motion;
};

const CharacterAssets characters[] = {
    {"chiwa", chiwaStart, chiwaEnd, kDefaultTouchMotion},
    {"airogu", airoguStart, airoguEnd, kAiroguTouchMotion},
};

static_assert(std::size(characters) == kCharacterCount);

constexpr uint32_t kBackground = 0x10111a;
constexpr uint32_t kText = 0xf2eff9;
constexpr uint32_t kButton = 0x303248;
constexpr int kControlsHeight = 32;
constexpr int kButtonWidth = 110;
constexpr int kButtonGap = 8;
constexpr int kButtonHeight = 26;
constexpr unsigned kLiveFps = STACKCHAN_DEVICE_STOPWATCH ? 30 : 60;
constexpr unsigned kDemoFps = 30;
constexpr unsigned kStageFps = 30;
#if !STACKCHAN_DEVICE_STOPWATCH
constexpr unsigned kDmaBytes = 8192;
uint8_t* dma = nullptr;
RearTouchSensor rearSensor;
RearTouchPress rearPress;
bool rearEnabled = false;
uint32_t lastRearPollMs = 0;
#endif

AssetPack pack;
RigPack rigPack;
RigScene scene;
Rect canvas{};
unsigned characterIndex = 0;
tinfl_decompressor* inflater = nullptr;
uint8_t* modelData = nullptr;
uint8_t* workspace = nullptr;
size_t modelCapacity = 0;
size_t featureCapacity = 0;
HairSpring demoHair;
LiveMotion liveMotion;
uint64_t completeDemos = 0;
unsigned demoExpression = 0;
uint16_t* liveFrame = nullptr;
uint8_t* faceStencil = nullptr;
uint16_t* allFeatures = nullptr;
TaskHandle_t renderTask = nullptr;
StaticSemaphore_t renderDoneStorage;
SemaphoreHandle_t renderDone = nullptr;
uint8_t* renderTiles[2]{};
constexpr int kTileRows = 136;
int originX, originY, buttonX, faceButtonX, buttonY;
bool ready = false;
bool live = false;
bool trackedTouch = false;
RigPose drawnPose{};
unsigned expressionIndex = 0;
int64_t modeStartedUs = 0;
int64_t lastDemoUpdateUs = 0;
int64_t lastInputUs = 0;
int64_t lastSlot = -1;
StageFacePack stageFaces;
WavePack stageHands;
bool stageReady = false;
bool stageMenu = false;
StageAction activeStage = StageAction::None;
StageFrame drawnStage{};

struct Measurements {
  int64_t beganUs = 0;
  int64_t lastFrameUs = 0;
  uint32_t count = 0;
  uint32_t maxDurationUs = 0;
  uint32_t maxGapUs = 0;
  uint32_t skipped = 0;
  uint32_t headFrames = 0;
  uint64_t totalUs = 0;
  uint64_t headUs = 0;

  void note(int64_t startUs, bool head = false) {
    const int64_t finishUs = esp_timer_get_time();
    const auto elapsedUs = static_cast<uint32_t>(finishUs - startUs);
    maxDurationUs = std::max(maxDurationUs, elapsedUs);
    if (lastFrameUs != 0) {
      maxGapUs = std::max(maxGapUs, static_cast<uint32_t>(finishUs - lastFrameUs));
    }
    lastFrameUs = finishUs;
    totalUs += elapsedUs;
    ++count;
    if (head) {
      ++headFrames;
      headUs += elapsedUs;
    }
  }

  void report(int64_t nowUs) {
    if (!Serial || nowUs - beganUs < 5000000) return;
    const float fps = count * 1000000.0f / (nowUs - beganUs);
    const auto average = count == 0 ? 0U : static_cast<unsigned>(totalUs / count);
    const auto headAverage = headFrames == 0 ? 0U : static_cast<unsigned>(headUs / headFrames);
    const int64_t previousFrame = lastFrameUs;
    Serial.printf("[keshin2d] mode=%s target=%u presented_fps=%.1f draw_avg_us=%u "
                  "draw_max_us=%u max_gap_us=%u skipped_slots=%u head_frames=%u head_avg_us=%u\n",
                  live ? "live" : "demo", live ? kLiveFps : kDemoFps, fps, average,
                  unsigned(maxDurationUs), unsigned(maxGapUs), unsigned(skipped), unsigned(headFrames),
                  headAverage);
    *this = {nowUs, previousFrame};
  }
} metrics;

bool inflate(tinfl_decompressor& inflater, const uint8_t* data, size_t inputBytes,
             uint8_t* output, size_t length) {
  size_t outputBytes = length;
  tinfl_init(&inflater);
  const auto status = tinfl_decompress(&inflater, data, &inputBytes, output, output,
                                       &outputBytes, TINFL_FLAG_PARSE_ZLIB_HEADER |
                                                     TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
  return status == TINFL_STATUS_DONE && outputBytes == length;
}

bool openPack(const CharacterAssets& character) {
  return pack.begin(character.start, uintptr_t(character.end) - uintptr_t(character.start)) &&
         rigPack.begin(pack);
}

bool decodeScene(const CharacterAssets& character) {
  return openPack(character) && pack.canvas() == canvas &&
         rigPack.decodedSize() <= modelCapacity &&
         inflate(*inflater, rigPack.compressed(), rigPack.compressedSize(),
                 modelData, rigPack.decodedSize()) &&
         scene.begin(modelData, rigPack.decodedSize());
}

bool reserveStorage() {
  for (const auto& character : characters) {
    if (!openPack(character) || !(pack.canvas() == canvas)) return false;
    modelCapacity = std::max(modelCapacity, rigPack.decodedSize());
  }
  // Reserve buffers once. The display retains its previous frame while the
  // shared model and feature storage are loaded for the next character.
  inflater = static_cast<tinfl_decompressor*>(
      heap_caps_malloc(sizeof(tinfl_decompressor), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
  modelData = static_cast<uint8_t*>(heap_caps_malloc(modelCapacity, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!inflater || !modelData) return false;
  for (const auto& character : characters) {
    if (!decodeScene(character)) return false;
    featureCapacity = std::max(featureCapacity, scene.featureBytes() * rigPack.count());
  }
  const size_t frameAndStencil = canvas.bytes() * 3 / 2;
  workspace = static_cast<uint8_t*>(
      heap_caps_malloc(frameAndStencil + featureCapacity, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!workspace) return false;
  liveFrame = reinterpret_cast<uint16_t*>(workspace);
  faceStencil = workspace + canvas.bytes();
  allFeatures = reinterpret_cast<uint16_t*>(workspace + frameAndStencil);
  return true;
}

template <typename Pack>
uint8_t* loadStagePack(const uint8_t* data, size_t size, size_t decoded, Pack& pack) {
  if (!decoded) return nullptr;
  auto* pixels = static_cast<uint8_t*>(heap_caps_malloc(decoded, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!pixels) return nullptr;
  if (inflate(*inflater, data + 8, size - 8, pixels, decoded) && pack.begin(pixels, decoded)) {
    return pixels;
  }
  free(pixels);
  return nullptr;
}

bool loadStageAssets() {
  const size_t faceSize = uintptr_t(stageEnd) - uintptr_t(stageStart);
  const size_t handSize = uintptr_t(waveEnd) - uintptr_t(waveStart);
  const size_t faceBytes = stageFaceDecodedBytes(stageStart, faceSize);
  const size_t handBytes = waveDecodedBytes(waveStart, handSize);
  auto* faces = loadStagePack(stageStart, faceSize, faceBytes, stageFaces);
  auto* hands = loadStagePack(waveStart, handSize, handBytes, stageHands);
  if (faces && hands) {
    Serial.printf("[keshin2d] acts=%u stage_psram=%u\n",
                  kStageActionCount, unsigned(faceBytes + handBytes));
    return true;
  }
  stageFaces = {};
  stageHands = {};
  free(faces);
  free(hands);
  Serial.println("[keshin2d] stage assets unavailable");
  return false;
}

bool loadCharacter(unsigned index) {
  if (!decodeScene(characters[index])) return false;
  const size_t faceBytes = scene.featureBytes();
  if (faceBytes * rigPack.count() > featureCapacity) return false;
  auto* features = reinterpret_cast<uint8_t*>(allFeatures);
  for (unsigned i = 0; i < rigPack.count(); ++i) {
    const auto expression = rigPack.expression(i);
    if (!inflate(*inflater, expression.compressed, expression.length, features + i * faceBytes, faceBytes)) {
      return false;
    }
  }
  characterIndex = index;
  Serial.printf("[keshin2d] character=%s layers=%u rig_bytes=%u expressions=%u\n",
                characters[index].name, scene.layerCount(), unsigned(rigPack.decodedSize()), rigPack.count());
  return true;
}

const char* expressionLabel() {
  return rigPack.expression(expressionIndex).label;
}

// Source pixels are in panel byte order. On CoreS3, overlap the next PSRAM copy
// with the previous internal-RAM DMA stripe. StopWatch's framebuffer driver
// already handles staging and flushing the clipped, even-aligned region.
void paint(Rect destination, const uint8_t* source, int sourceStride, int sourceX, int sourceY) {
  auto& lcd = M5.Display;
  const int x = originX + destination.x;
  const int y = originY + destination.y;
#if !STACKCHAN_DEVICE_STOPWATCH
  if (dma) {
    const int rowBytes = destination.w * 2;
    const int stripeRows = kDmaBytes / rowBytes;
    const uint8_t* row = source + (sourceY * sourceStride + sourceX) * 2;
    unsigned buffer = 0;
    lcd.startWrite();
    lcd.setAddrWindow(x, y, destination.w, destination.h);
    for (int remaining = destination.h; remaining > 0;) {
      const int height = std::min(stripeRows, remaining);
      uint8_t* stripe = dma + buffer * kDmaBytes;
      for (int i = 0; i < height; ++i) {
        std::memcpy(stripe + i * rowBytes, row, rowBytes);
        row += sourceStride * 2;
      }
      lcd.waitDMA();
      lcd.writePixelsDMA(reinterpret_cast<const lgfx::swap565_t*>(stripe), height * destination.w);
      buffer ^= 1;
      remaining -= height;
    }
    lcd.waitDMA();
    lcd.endWrite();
    return;
  }
#endif
  // Keep the framebuffer stride when sending a clipped region.
  lcd.setClipRect(x, y, destination.w, destination.h);
  lcd.pushImageDMA(x - sourceX, y - sourceY, sourceStride, destination.h + sourceY,
                   reinterpret_cast<const lgfx::swap565_t*>(source));
  lcd.waitDMA();
  lcd.clearClipRect();
}

void paintControl() {
  auto& lcd = M5.Display;
  lcd.startWrite();
  lcd.fillRoundRect(buttonX, buttonY, kButtonWidth, kButtonHeight, 9, kButton);
  lcd.setFont(&fonts::Font2);
  lcd.setTextColor(kText, kButton);
  const char* label = live ? "Live" : "Demo";
  lcd.drawCenterString(String(label) + "  >",
                       buttonX + kButtonWidth / 2, buttonY + 5);
  {
    lcd.fillRoundRect(faceButtonX, buttonY, kButtonWidth, kButtonHeight, 9, kButton);
    lcd.drawCenterString(String(live ? expressionLabel() : "Face") + "  >",
                         faceButtonX + kButtonWidth / 2, buttonY + 5);
  }
  lcd.endWrite();
}

struct RenderJob {
  RigPose pose;
  Rect clip;
  const uint16_t* features;
  unsigned expression;
  unsigned overlay;
  RigTransform camera;
  WaveFrame wave;
  StageFaceArt stage;
};

RenderJob upperJob{};

void renderTile(const RenderJob& job, uint8_t* tile) {
  if (!tile) {
    drawRig(scene, canvas, job.clip, liveFrame, faceStencil,
            job.features, job.expression, job.overlay, job.pose, 0, kRigBackground,
            job.camera, job.wave, job.stage);
    return;
  }
  auto* pixels = reinterpret_cast<uint16_t*>(tile);
  auto* mask = tile + canvas.w * kTileRows * 2;
  const Rect clip = job.clip;
  for (int y = clip.y; y < clip.y + clip.h; y += kTileRows) {
    const int h = std::min(kTileRows, clip.y + clip.h - y);
    const Rect band{clip.x, y, clip.w, h};
    drawRig(scene, canvas, band, pixels, mask, job.features, job.expression, job.overlay, job.pose,
            y, kRigBackground, job.camera, job.wave, job.stage);
    if (clip.w == canvas.w) {
      std::memcpy(liveFrame + y * canvas.w, pixels, size_t(h) * canvas.w * 2);
    } else {
      for (int row = 0; row < h; ++row) {
        std::memcpy(liveFrame + (y + row) * canvas.w + clip.x,
                    pixels + row * canvas.w + clip.x, clip.w * 2);
      }
    }
  }
}

void renderWorker(void*) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    renderTile(upperJob, renderTiles[1]);
    xSemaphoreGive(renderDone);
  }
}

void paintPose(RigPose pose, Rect clip, unsigned expression, RigTransform camera = {},
               const WaveFrame& wave = {}, StageFaceArt stage = {}) {
  if (clip.w <= 0 || clip.h <= 0) return;
  const unsigned overlay = rigPack.expression(expression).browOverlay;
  const auto* face = allFeatures + expression * (scene.featureBytes() / 2);
  RenderJob job{pose, clip, face, expression, overlay, camera, wave, stage};
  if (renderTask && clip.h >= canvas.h / 2) {
    // Both cores render to disjoint scanlines of the same framebuffer.
    const int upperHeight = std::clamp((canvas.h * 45 / 100) - clip.y, 2, std::min(clip.h - 2, kTileRows)) & ~1;
    upperJob = job;
    upperJob.clip.h = upperHeight;
    job.clip.y += upperHeight;
    job.clip.h -= upperHeight;
    xTaskNotifyGive(renderTask);
    renderTile(job, renderTiles[0]);
    xSemaphoreTake(renderDone, portMAX_DELAY);
  } else {
    renderTile(job, renderTiles[0]);
  }
  paint(clip, reinterpret_cast<const uint8_t*>(liveFrame), canvas.w, clip.x, clip.y);
}

void finishStage(int64_t nowUs, bool completed) {
  if (activeStage == StageAction::None) return;
  const auto& info = kStageActions[unsigned(activeStage)];
  const auto elapsedUs = std::max<int64_t>(1, nowUs - modeStartedUs);
  const auto average = metrics.count ? unsigned(metrics.totalUs / metrics.count) : 0;
  Serial.printf("[keshin2d] act=%s result=%s frames=%u fps=%.1f draw_avg_us=%u "
                "draw_max_us=%u skipped=%u\n",
                info.id, completed ? "complete" : "interrupted", unsigned(metrics.count),
                metrics.count * 1000000.0f / elapsedUs, average,
                unsigned(metrics.maxDurationUs), unsigned(metrics.skipped));
  activeStage = StageAction::None;
}

void changeMode(bool useLive) {
  finishStage(esp_timer_get_time(), false);
  live = useLive;
  trackedTouch = false;
  completeDemos = 0;
  if (live) {
    drawnPose = {};
    paintPose(drawnPose, canvas, expressionIndex);
  } else {
    const DemoPose start = sampleDemo(pack, 0);
    drawnPose = start.rig;
    demoExpression = start.expression;
    demoHair.reset(float(drawnPose.yaw) / kHeadPoseLimit);
    paintPose(drawnPose, canvas, demoExpression);
  }
  paintControl();

  modeStartedUs = esp_timer_get_time();
  if (live) liveMotion.reset(uint32_t(modeStartedUs / 1000), characters[characterIndex].motion);
  else lastDemoUpdateUs = modeStartedUs;
  lastSlot = 0;
  metrics = {modeStartedUs};
  Serial.printf("[keshin2d] mode=%s\n", live ? "live" : "demo");
}

void updateDemo(int64_t nowUs) {
  const int64_t startedUs = esp_timer_get_time();
  const uint64_t elapsedUs = nowUs - modeStartedUs;
  DemoPose frame = sampleDemo(pack, elapsedUs);
  const float dt = std::clamp((nowUs - lastDemoUpdateUs) * 0.000001f, 0.0f, 0.1f);
  lastDemoUpdateUs = nowUs;
  frame.rig.sway = demoHair.update(float(frame.rig.yaw) / kHeadPoseLimit, dt);
  paintPose(frame.rig, motionDamage(scene, canvas, drawnPose, frame.rig), frame.expression);
  drawnPose = frame.rig;
  if (frame.expression != demoExpression) {
    demoExpression = frame.expression;
    Serial.printf("[keshin2d] demo_expression=%s\n", rigPack.expression(frame.expression).label);
  }
  if (elapsedUs / pack.durationUs() != completeDemos) {
    completeDemos = elapsedUs / pack.durationUs();
    Serial.printf("[keshin2d] demo_laps=%u\n", unsigned(completeDemos));
  }
  metrics.note(startedUs, true);
}

void updateLive(int64_t nowUs, bool faceChanged = false) {
  const auto touch = M5.Touch.getDetail();
  const RigPose next = liveMotion.update(uint32_t(nowUs / 1000),
      {originX, originY, canvas.w, canvas.h}, trackedTouch, touch.x, touch.y);
  const bool moved = next.yaw != drawnPose.yaw || next.pitch != drawnPose.pitch ||
                     next.sway != drawnPose.sway || next.roll != drawnPose.roll ||
                     next.lift != drawnPose.lift;
  const bool eyesChanged = next.eyes != drawnPose.eyes;
  if (!faceChanged && !moved && !eyesChanged) return;
  const int64_t startedUs = esp_timer_get_time();
  const Rect clip = moved || faceChanged ? motionDamage(scene, canvas, drawnPose, next) :
      eyeDamage(scene, canvas, next);
  if (clip.w && clip.h) paintPose(next, clip, expressionIndex);
  drawnPose = next;
  metrics.note(startedUs, moved);
}

void cycleExpression() {
  const int64_t startedUs = esp_timer_get_time();
  expressionIndex = (expressionIndex + 1) % rigPack.count();
  if (live && activeStage == StageAction::None) {
    updateLive(esp_timer_get_time(), true);
    paintControl();
  } else {
    changeMode(true);
  }
  Serial.printf("[keshin2d] expression=%u/%u label=%s switch_us=%u\n",
                expressionIndex + 1, rigPack.count(), expressionLabel(),
                unsigned(esp_timer_get_time() - startedUs));
}

void switchCharacter() {
  const int64_t startedUs = esp_timer_get_time();
  const unsigned previous = characterIndex;
  const unsigned next = (previous + 1) % std::size(characters);
  if (!loadCharacter(next)) {
    ready = loadCharacter(previous);
    Serial.println("[keshin2d] character switch failed");
    return;
  }
  changeMode(live);
  Serial.printf("[keshin2d] switched=%s mode=%s switch_us=%u\n",
                characters[characterIndex].name, live ? "live" : "demo",
                unsigned(esp_timer_get_time() - startedUs));
}

#if !STACKCHAN_DEVICE_STOPWATCH
bool rearTapped(uint32_t nowMs) {
  if (!rearEnabled || nowMs - lastRearPollMs < 20) return false;
  lastRearPollMs = nowMs;
  bool touching;
  return rearSensor.read(touching) && rearPress.update(nowMs, touching);
}
#endif

void updateStage(int64_t nowUs) {
  const auto elapsedMs = uint32_t((nowUs - modeStartedUs) / 1000);
  const auto character = static_cast<Character>(characterIndex);
  const auto frame = stageFrame(activeStage, elapsedMs, canvas, {{}, live ? expressionIndex : 0},
                                stageHands.hand(character), character);
  const auto art = stageFaces.face(character, frame.face.rig.stageFace);
  const auto previousArt = stageFaces.face(character, drawnStage.face.rig.stageFace);
  const Rect clip = lastSlot < 0 ? canvas : stageDamage(scene, canvas, drawnStage, frame, previousArt, art);
  if (clip.w && clip.h) {
    paintPose(frame.face.rig, clip, frame.face.expression, frame.camera, frame.wave, art);
    metrics.note(nowUs, true);
  }
  drawnStage = frame;
}

Rect stageButton(unsigned index) {
  constexpr unsigned columns = 3;
  constexpr int gap = 7;
  auto& lcd = M5.Display;
  const int menuWidth = std::min(330, lcd.width() - (STACKCHAN_DEVICE_STOPWATCH ? 90 : 32));
  const int itemWidth = (menuWidth - 2 * gap) / columns;
  const unsigned row = index / columns;
  const int count = int(std::min(columns, kStageActionCount - row * columns));
  const int rowWidth = count * itemWidth + (count - 1) * gap;
  return {(lcd.width() - rowWidth) / 2 + int(index % columns) * (itemWidth + gap),
          lcd.height() / 2 - 67 + int(row) * 43, itemWidth, 35};
}

Rect stageBack() {
  auto& lcd = M5.Display;
  return {(lcd.width() - 100) / 2, lcd.height() / 2 + 69, 100, 31};
}

void drawStageButton(Rect box, const char* label) {
  auto& lcd = M5.Display;
  lcd.fillRoundRect(box.x, box.y, box.w, box.h, 8, kButton);
  lcd.setTextColor(kText, kButton);
  lcd.drawCenterString(label, box.x + box.w / 2, box.y + (box.h - lcd.fontHeight()) / 2);
}

void showStageMenu() {
  finishStage(esp_timer_get_time(), false);
  stageMenu = true;
  trackedTouch = false;
  auto& lcd = M5.Display;
  lcd.startWrite();
  lcd.fillScreen(kBackground);
  lcd.setFont(&fonts::Font2);
  lcd.setTextColor(kText, kBackground);
  lcd.drawCenterString("Acts", lcd.width() / 2, lcd.height() / 2 - 103);
  for (unsigned i = 0; i < kStageActionCount; ++i) {
    drawStageButton(stageButton(i), kStageActions[i + 1].label);
  }
  drawStageButton(stageBack(), "Back");
  lcd.endWrite();
}

void startStage(StageAction action) {
  stageMenu = false;
  activeStage = action;
  M5.Display.fillScreen(kBackground);
  paintControl();
  modeStartedUs = esp_timer_get_time();
  lastSlot = -1;
  metrics = {modeStartedUs};
  Serial.printf("[keshin2d] act=%s character=%s\n",
                kStageActions[unsigned(action)].id, characters[characterIndex].name);
}

bool hit(const m5::Touch_Class::touch_detail_t& touch, Rect box) {
  const auto inside = [box](int x, int y) {
    return x >= box.x && x < box.x + box.w && y >= box.y && y < box.y + box.h;
  };
  return inside(touch.base_x, touch.base_y) && inside(touch.x, touch.y);
}

void pollInput(int64_t nowUs) {
  if (nowUs - lastInputUs < 5000) return;
  lastInputUs = nowUs;
  M5.update();
  const auto touch = M5.Touch.getDetail();
  const bool modeClicked = STACKCHAN_DEVICE_STOPWATCH && M5.BtnA.wasClicked();
  const bool modeHeld = STACKCHAN_DEVICE_STOPWATCH && M5.BtnA.wasHold();
  if (stageMenu) {
    const bool clicked = touch.wasClicked();
    if (modeClicked || (clicked && hit(touch, stageBack()))) {
      stageMenu = false;
      M5.Display.fillScreen(kBackground);
      changeMode(live);
    } else if (clicked) {
      for (unsigned i = 0; i < kStageActionCount; ++i) {
        if (!hit(touch, stageButton(i))) continue;
        startStage(StageAction(i + 1));
        break;
      }
    }
    return;
  }
  const bool overMode = hit(touch, {buttonX, buttonY, kButtonWidth, kButtonHeight});
  const bool overFace = hit(touch, {faceButtonX, buttonY, kButtonWidth, kButtonHeight});
#if STACKCHAN_DEVICE_STOPWATCH
  const bool selectCharacter = M5.BtnB.wasDoubleClicked();
  const bool nextExpression = M5.BtnB.wasSingleClicked();
#else
  const bool selectCharacter = rearTapped(uint32_t(nowUs / 1000));
  constexpr bool nextExpression = false;
#endif
  if (selectCharacter || (overFace && touch.wasHold())) {
    switchCharacter();
    return;
  }
  if ((overFace && touch.wasClicked()) || nextExpression) {
    cycleExpression();
    return;
  }
  if (stageReady && (modeHeld || (overMode && touch.wasHold()))) {
    showStageMenu();
    return;
  }
  if ((overMode && touch.wasClicked()) || modeClicked) {
    changeMode(!live);
    return;
  }
  const bool onAvatar = touch.base_x >= originX && touch.base_x < originX + canvas.w &&
                        touch.base_y >= originY && touch.base_y < originY + canvas.h;
  trackedTouch = M5.Touch.getCount() && touch.isPressed() && onAvatar;
  if (trackedTouch && (!live || activeStage != StageAction::None)) {
    changeMode(true);
    trackedTouch = true;
  }
}

void errorScreen(const char* message) {
  M5.Display.setTextColor(kText, kBackground);
  M5.Display.setFont(&fonts::Font2);
  M5.Display.drawCenterString(message, M5.Display.width() / 2, M5.Display.height() / 2);
  Serial.printf("[keshin2d] %s\n", message);
}
}  // namespace

void setup() {
  Serial.begin(115200);
  auto config = M5.config();
  config.internal_imu = false;
  config.internal_rtc = false;
  config.internal_spk = false;
  config.internal_mic = false;
  M5.begin(config);
#if STACKCHAN_DEVICE_STOPWATCH
  M5.BtnA.setHoldThresh(500);
  M5.BtnB.setHoldThresh(330);
#endif
  M5.Display.setRotation(STACKCHAN_DEVICE_STOPWATCH ? 0 : 1);
  M5.Display.setColorDepth(16);
  M5.Display.fillScreen(kBackground);
  const int screenW = M5.Display.width();
  const int screenH = M5.Display.height();
  if (!openPack(characters[characterIndex])) {
    errorScreen("Invalid animation data");
    return;
  }
  canvas = pack.canvas();
  if (canvas.w > screenW || canvas.h + kControlsHeight > screenH ||
      (STACKCHAN_DEVICE_STOPWATCH ? screenW != screenH : screenW != 320 || screenH != 240)) {
    errorScreen("Wrong display for this build");
    return;
  }
  originX = ((screenW - canvas.w) / 2) & ~1;
  originY = ((screenH - canvas.h - kControlsHeight) / 2) & ~1;
  buttonY = (originY + canvas.h + screenH - kButtonHeight) / 2;
  M5.Display.setFont(&fonts::Font2);
  M5.Display.setTextColor(kText, kBackground);
  M5.Display.drawCenterString("Loading Chiwa", screenW / 2, screenH / 2);
#if !STACKCHAN_DEVICE_STOPWATCH
  dma = static_cast<uint8_t*>(heap_caps_malloc(2 * kDmaBytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
#endif
  if (!reserveStorage() || !loadCharacter(characterIndex)) {
    free(inflater);
    free(modelData);
    free(workspace);
    M5.Display.fillScreen(kBackground);
    errorScreen("Unable to load live poses");
    return;
  }
  stageReady = loadStageAssets();
  Serial.printf("[keshin2d] demo_keys=%u rate=%u duration_ms=%u\n",
                pack.keyCount(), pack.sampleRate(), unsigned(pack.durationUs() / 1000));
  renderDone = xSemaphoreCreateBinaryStatic(&renderDoneStorage);
  if (renderDone) xTaskCreatePinnedToCore(renderWorker, "keshin2d-draw", 6144, nullptr, 1, &renderTask, 0);
  const size_t tileBytes = canvas.w * kTileRows * 3;
  for (unsigned core = 0; core < (renderTask ? 2U : 1U); ++core) {
    if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) < tileBytes + 60000) break;
    renderTiles[core] = static_cast<uint8_t*>(heap_caps_malloc(tileBytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
  }
  Serial.printf("[keshin2d] rig_render_cores=%u tile_sram=%u free_sram=%u\n",
                renderTask ? 2U : 1U, unsigned((bool(renderTiles[0]) + bool(renderTiles[1])) * tileBytes),
                unsigned(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)));
  const int controlsWidth = 2 * kButtonWidth + kButtonGap;
  buttonX = (screenW - controlsWidth) / 2;
  faceButtonX = buttonX + kButtonWidth + kButtonGap;
  M5.Display.fillScreen(kBackground);
  changeMode(false);
#if !STACKCHAN_DEVICE_STOPWATCH
  rearEnabled = rearSensor.begin();
  rearPress.reset(millis());
  Serial.printf("[keshin2d] rear_touch=%s\n", rearEnabled ? "ready" : "unavailable");
#endif
  ready = true;
  Serial.printf("[keshin2d] display=%dx%d image=%dx%d free_psram=%u\n",
                screenW, screenH, canvas.w, canvas.h, unsigned(ESP.getFreePsram()));
}

void loop() {
  if (!ready) {
    delay(10);
    return;
  }
  pollInput(esp_timer_get_time());
  const int64_t nowUs = esp_timer_get_time();
  if (stageMenu) {
    delay(1);
    return;
  }

  const bool acting = activeStage != StageAction::None;
  if (acting && (nowUs - modeStartedUs) / 1000 >= stageDuration(activeStage)) {
    finishStage(nowUs, true);
    changeMode(live);
    return;
  }
  const unsigned fps = acting ? kStageFps : (live ? kLiveFps : kDemoFps);
  const int64_t slot = (nowUs - modeStartedUs) * fps / 1000000;
  if (slot > lastSlot) {
    if (slot > lastSlot + 1) metrics.skipped += slot - lastSlot - 1;
    if (acting) {
      updateStage(nowUs);
    } else if (live) {
      updateLive(nowUs);
    } else {
      updateDemo(nowUs);
    }
    lastSlot = slot;
  }
  if (!acting) metrics.report(esp_timer_get_time());
  delay(1);
}
