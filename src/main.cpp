#include <Arduino.h>
#include <M5Unified.h>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <iterator>
#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <esp32s3/rom/miniz.h>
#include <freertos/semphr.h>

#include "ActionMenu.h"
#include "AssetPack.h"
#include "DemoMotion.h"
#include "FeatureAtlas.h"
#include "Gestures.h"
#include "LiveMotion.h"
#include "ModelAppearance.h"
#include "ModelBundle.h"
#include "RearTouch.h"
#include "RigRenderer.h"
#include "StageAction.h"

#if STACKCHAN_DEVICE_STOPWATCH
#define KESHIN2D_BOARD_ASSET "stopwatch_bin"
#else
#define KESHIN2D_BOARD_ASSET "cores3_bin"
#endif
extern const uint8_t modelsStart[] asm("_binary_assets_upstream_" KESHIN2D_BOARD_ASSET "_start");
extern const uint8_t modelsEnd[] asm("_binary_assets_upstream_" KESHIN2D_BOARD_ASSET "_end");
extern const uint8_t stageStart[] asm("_binary_assets_stage_stage_stopwatch_bin_start");
extern const uint8_t stageEnd[] asm("_binary_assets_stage_stage_stopwatch_bin_end");
extern const uint8_t waveStart[] asm("_binary_assets_stage_wave_stopwatch_bin_start");
extern const uint8_t waveEnd[] asm("_binary_assets_stage_wave_stopwatch_bin_end");
#undef KESHIN2D_BOARD_ASSET

namespace {
using namespace keshin2d;

struct CharacterInfo {
  const char* name;
  TouchMotion motion;
};

constexpr CharacterInfo characters[] = {
    {"chiwa", kDefaultTouchMotion},
    {"airogu", kAiroguTouchMotion},
    {"kurage", kDefaultTouchMotion},
};

static_assert(std::size(characters) == kCharacterCount);

constexpr uint32_t kBackground = 0x10111a;
constexpr uint32_t kText = 0xf2eff9;
constexpr uint32_t kButton = 0x303248;
constexpr int kControlsHeight = 32;
constexpr int kButtonWidth = 110;
constexpr int kButtonGap = 8;
constexpr int kButtonHeight = STACKCHAN_DEVICE_STOPWATCH ? 40 : 26;
constexpr unsigned kLiveFps = STACKCHAN_DEVICE_STOPWATCH ? 30 : 60;
constexpr unsigned kDemoFps = 30;
constexpr unsigned kStageFps = 30;
constexpr Rect kArtwork{0, 0, 320, 336};
constexpr Rect canvas = STACKCHAN_DEVICE_STOPWATCH ? kArtwork : Rect{0, 0, 224, 208};
const RigTransform view = RigTransform::fit(kArtwork, canvas);
#if !STACKCHAN_DEVICE_STOPWATCH
constexpr unsigned kDmaBytes = 8192;
uint8_t* dma = nullptr;
RearTouchSensor rearSensor;
RearTouchPress rearPress;
bool rearEnabled = false;
uint32_t lastRearPollMs = 0;
#endif

AssetPack pack, demoPack;
RigPack rigPack;
RigScene scene;
ModelBundle models;
unsigned characterIndex = unsigned(Character::Chiwa);
bool chibi = false;
tinfl_decompressor* inflater = nullptr;
uint8_t* modelData = nullptr;
uint8_t* featureAtlas = nullptr;
uint8_t* workspace = nullptr;
uint8_t* handData = nullptr;
uint8_t* modelFaceData = nullptr;
uint32_t* hairPalette = nullptr;
int hairHue = 0;
size_t modelCapacity = 0;
size_t featureCapacity = 0;
size_t atlasCapacity = 0;
unsigned cachedFace = kExpressionCount;
unsigned displayedFace = kExpressionCount;
FeatureDecoder atlasDecoder;
TaskHandle_t atlasTask = nullptr;
StaticSemaphore_t atlasDoneStorage;
SemaphoreHandle_t atlasDone = nullptr;
std::atomic<size_t> atlasAvailable{0};
std::atomic<bool> atlasCancelled{false};
bool atlasJobPosted = false;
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
StageFacePack modelStageFaces;
WavePack gestures;
Menu menu = Menu::Closed;
ActionMenuLayout menuLayout;
MenuPress menuPress;
StageAction activeStage = StageAction::None;
const Gesture* activeGesture = nullptr;
StageFrame drawnStage{};
bool changingForm = false;
bool formSwapped = false;
RigPose formPose{};
unsigned formExpression = 0;
int64_t lastFormFrameUs = 0;
int64_t formRequestedUs = 0;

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

bool openPack(const ModelAssets& assets) {
  if (!pack.begin(assets.model.data, assets.model.size) || !(pack.canvas() == kArtwork) ||
      !rigPack.begin(pack)) return false;
  for (unsigned i = 0; i < pack.keyCount(); ++i) {
    if (pack.motion(i).expression >= rigPack.count()) return false;
  }
  return true;
}

void* psram(size_t size) {
  return heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

bool reserveStorage() {
  size_t handCapacity = 0, faceCapacity = 0;
  for (unsigned i = 0; i < kCharacterCount; ++i) {
    for (bool form : {false, true}) {
      const auto& assets = models.model(Character(i), form);
      if (!openPack(assets)) return false;
      modelCapacity = std::max(modelCapacity, rigPack.decodedSize());
      atlasCapacity = std::max(atlasCapacity, rigPack.atlasDecodedSize());
      featureCapacity = std::max(featureCapacity, assets.featureBytes);
      handCapacity = std::max(handCapacity, waveDecodedBytes(assets.hands.data, assets.hands.size));
      faceCapacity = std::max(faceCapacity, stageFaceDecodedBytes(assets.faces.data, assets.faces.size));
    }
  }
  inflater = static_cast<tinfl_decompressor*>(
      heap_caps_malloc(sizeof(tinfl_decompressor), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
  modelData = static_cast<uint8_t*>(psram(modelCapacity));
  featureAtlas = static_cast<uint8_t*>(psram(atlasCapacity));
  handData = static_cast<uint8_t*>(psram(handCapacity));
  modelFaceData = static_cast<uint8_t*>(psram(faceCapacity));
  hairPalette = static_cast<uint32_t*>(psram(65536 * sizeof(uint32_t)));
  const size_t frameAndStencil = canvas.bytes() * 3 / 2;
  workspace = static_cast<uint8_t*>(psram(frameAndStencil + featureCapacity));
  if (!inflater || !modelData || !featureAtlas || !handData || !modelFaceData || !hairPalette || !workspace) {
    Serial.printf("[keshin2d] memory allocation failed, atlas_bytes=%u free_psram=%u\n",
                  unsigned(atlasCapacity), unsigned(ESP.getFreePsram()));
    return false;
  }
  liveFrame = reinterpret_cast<uint16_t*>(workspace);
  faceStencil = workspace + canvas.bytes();
  allFeatures = reinterpret_cast<uint16_t*>(workspace + frameAndStencil);
  return true;
}

template <typename Pack>
void loadStagePack(const uint8_t* data, size_t size, size_t decoded, Pack& pack) {
  if (!decoded) return;
  auto* pixels = static_cast<uint8_t*>(psram(decoded));
  if (!pixels) return;
  if (inflate(*inflater, data + 8, size - 8, pixels, decoded) && pack.begin(pixels, decoded)) return;
  pack = {};
  free(pixels);
}

void loadStageAssets() {
  const size_t faceSize = uintptr_t(stageEnd) - uintptr_t(stageStart);
  const size_t handSize = uintptr_t(waveEnd) - uintptr_t(waveStart);
  loadStagePack(stageStart, faceSize, stageFaceDecodedBytes(stageStart, faceSize), stageFaces);
  loadStagePack(waveStart, handSize, waveDecodedBytes(waveStart, handSize), stageHands);
}

void decodeRemainingFaces() {
  constexpr size_t sliceBytes = 64 * 1024;
  const int64_t start = esp_timer_get_time();
  while (atlasDecoder.readyBytes() < atlasDecoder.length() && !atlasCancelled.load()) {
    const size_t end = std::min(atlasDecoder.length(), atlasDecoder.readyBytes() + sliceBytes);
    if (!atlasDecoder.decodeTo(end)) {
      Serial.println("[keshin2d] unable to finish expression atlas");
      return;
    }
    // Pixels already published are never changed by the decoder.
    atlasAvailable.store(end);
    vTaskDelay(1);
  }
  if (!atlasCancelled.load()) {
    Serial.printf("[keshin2d] expressions_ready_ms=%u\n",
                  unsigned((esp_timer_get_time() - start) / 1000));
  }
}

void atlasWorker(void*) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    decodeRemainingFaces();
    xSemaphoreGive(atlasDone);
  }
}

void cancelAtlasJob() {
  if (!atlasJobPosted) return;
  atlasCancelled.store(true);
  xSemaphoreTake(atlasDone, portMAX_DELAY);
  atlasJobPosted = false;
}

void finishAtlasInBackground() {
  atlasCancelled.store(false);
  if (atlasTask) {
    atlasJobPosted = true;
    xTaskNotifyGive(atlasTask);
  } else {
    decodeRemainingFaces();
  }
}

unsigned availableFace(unsigned expression) {
  return expression < rigPack.count() && rigPack.faceReadyBytes(expression) <= atlasAvailable.load() ?
      expression : 0;
}

const uint16_t* featuresFor(unsigned expression) {
  if (expression >= rigPack.count()) return nullptr;
  if (cachedFace == expression) return allFeatures;
  cachedFace = kExpressionCount;
  if (!scene.copyFeatures(rigPack.expression(expression), featureAtlas, atlasAvailable.load(), allFeatures)) {
    Serial.printf("[keshin2d] invalid face atlas entry %u\n", expression);
    return nullptr;
  }
  cachedFace = expression;
  return allFeatures;
}

bool loadCharacter(unsigned index, bool form) {
  cancelAtlasJob();
  const int64_t start = esp_timer_get_time();
  const auto& assets = models.model(Character(index), form);
  if (!openPack(assets) || rigPack.decodedSize() > modelCapacity ||
      !inflate(*inflater, rigPack.compressed(), rigPack.compressedSize(), modelData, rigPack.decodedSize()) ||
      !scene.begin(modelData, rigPack.decodedSize(), rigPack.count()) ||
      scene.featureBytes() != assets.featureBytes || scene.featureBytes() > featureCapacity ||
      !atlasDecoder.begin(rigPack, featureAtlas, atlasCapacity) ||
      !atlasDecoder.decodeTo(rigPack.faceReadyBytes(0))) return false;
  atlasAvailable.store(atlasDecoder.readyBytes());
  cachedFace = displayedFace = kExpressionCount;
  if (!featuresFor(0)) return false;

  gestures = {};
  const size_t hands = waveDecodedBytes(assets.hands.data, assets.hands.size);
  if (hands && inflate(*inflater, assets.hands.data + 8, assets.hands.size - 8, handData, hands)) {
    if (!gestures.begin(handData, hands) || !gestures.handAt(15)) gestures = {};
  }
  modelStageFaces = {};
  const size_t faces = stageFaceDecodedBytes(assets.faces.data, assets.faces.size);
  if (faces && inflate(*inflater, assets.faces.data + 8, assets.faces.size - 8, modelFaceData, faces))
    modelStageFaces.begin(modelFaceData, faces);

  expressionIndex %= rigPack.count();
  characterIndex = index;
  chibi = form;
  demoPack = pack;
  if (pack.keyCount() <= 2) {
    const auto source = models.model(Character(index)).model;
    if (!demoPack.begin(source.data, source.size)) return false;
  }
  if (hairHue) tintHair(scene, hairPalette, hairHue);
  Serial.printf("[keshin2d] character=%s chibi=%u layers=%u rig_bytes=%u expressions=%u initial_load_ms=%u\n",
                characters[index].name, unsigned(chibi), scene.layerCount(),
                unsigned(rigPack.decodedSize()), rigPack.count(), unsigned((esp_timer_get_time() - start) / 1000));
  finishAtlasInBackground();
  return true;
}

StageFaceArt artFor(StageFace face) {
  const auto art = modelStageFaces.faceAt(0, face);
  return art.record || chibi ? art : stageFaces.face(Character(characterIndex), face);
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
  lcd.setTextSize(1);
  lcd.setTextColor(kText, kButton);
  const char* label = live ? "Live" : "Demo";
  lcd.drawCenterString(String(label) + "  >",
                       buttonX + kButtonWidth / 2, buttonY + (kButtonHeight - lcd.fontHeight()) / 2);
  {
    lcd.fillRoundRect(faceButtonX, buttonY, kButtonWidth, kButtonHeight, 9, kButton);
    lcd.drawCenterString(String(live ? expressionLabel() : "Face") + "  >",
                         faceButtonX + kButtonWidth / 2, buttonY + (kButtonHeight - lcd.fontHeight()) / 2);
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
  WaveFrame secondHand;
  const uint32_t* hairPalette;
  unsigned formLight;
};

RenderJob upperJob{};

void renderTile(const RenderJob& job, uint8_t* tile) {
  if (!tile) {
    drawRig(scene, canvas, job.clip, liveFrame, faceStencil,
            job.features, job.expression, job.overlay, job.pose, 0, kRigBackground,
            job.camera, job.wave, job.stage, job.secondHand, job.hairPalette, job.formLight);
    return;
  }
  auto* pixels = reinterpret_cast<uint16_t*>(tile);
  auto* mask = tile + canvas.w * kTileRows * 2;
  const Rect clip = job.clip;
  for (int y = clip.y; y < clip.y + clip.h; y += kTileRows) {
    const int h = std::min(kTileRows, clip.y + clip.h - y);
    const Rect band{clip.x, y, clip.w, h};
    drawRig(scene, canvas, band, pixels, mask, job.features, job.expression, job.overlay, job.pose,
            y, kRigBackground, job.camera, job.wave, job.stage, job.secondHand, job.hairPalette, job.formLight);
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

void paintPose(RigPose pose, Rect clip, unsigned expression, RigTransform camera = view,
               const WaveFrame& wave = {}, StageFaceArt stage = {},
               const WaveFrame& secondHand = {}, unsigned formLight = 0) {
  expression = availableFace(expression);
  if (expression != displayedFace) clip = canvas;
  if (clip.w <= 0 || clip.h <= 0) return;
  const auto* face = featuresFor(expression);
  if (!face) return;
  const unsigned overlay = rigPack.expression(expression).browOverlay;
  RenderJob job{pose, clip, face, expression, overlay, camera, wave, stage, secondHand,
                hairHue ? hairPalette : nullptr, formLight};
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
  displayedFace = expression;
}

void finishStage(int64_t nowUs, bool completed) {
  if (activeStage == StageAction::None && !activeGesture) return;
  const char* name = activeGesture ? activeGesture->label : kStageActions[unsigned(activeStage)].id;
  const auto elapsedUs = std::max<int64_t>(1, nowUs - modeStartedUs);
  const auto average = metrics.count ? unsigned(metrics.totalUs / metrics.count) : 0;
  Serial.printf("[keshin2d] act=%s result=%s frames=%u fps=%.1f draw_avg_us=%u "
                "draw_max_us=%u skipped=%u\n",
                name, completed ? "complete" : "interrupted", unsigned(metrics.count),
                metrics.count * 1000000.0f / elapsedUs, average,
                unsigned(metrics.maxDurationUs), unsigned(metrics.skipped));
  activeStage = StageAction::None;
  activeGesture = nullptr;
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
    const DemoPose start = sampleDemo(demoPack, 0);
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
  DemoPose frame = sampleDemo(demoPack, elapsedUs);
  const float dt = std::clamp((nowUs - lastDemoUpdateUs) * 0.000001f, 0.0f, 0.1f);
  lastDemoUpdateUs = nowUs;
  frame.rig.sway = demoHair.update(float(frame.rig.yaw) / kHeadPoseLimit, dt);
  paintPose(frame.rig, motionDamage(scene, canvas, drawnPose, frame.rig, view), frame.expression);
  drawnPose = frame.rig;
  if (frame.expression != demoExpression) {
    demoExpression = frame.expression;
    Serial.printf("[keshin2d] demo_expression=%s\n", rigPack.expression(frame.expression).label);
  }
  if (elapsedUs / demoPack.durationUs() != completeDemos) {
    completeDemos = elapsedUs / demoPack.durationUs();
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
  faceChanged |= displayedFace != availableFace(expressionIndex);
  if (!faceChanged && !moved && !eyesChanged) return;
  const int64_t startedUs = esp_timer_get_time();
  const Rect clip = moved || faceChanged ? motionDamage(scene, canvas, drawnPose, next, view) :
      eyeDamage(scene, canvas, next, view);
  if (clip.w && clip.h) paintPose(next, clip, expressionIndex);
  drawnPose = next;
  metrics.note(startedUs, moved);
}

void cycleExpression() {
  const int64_t startedUs = esp_timer_get_time();
  expressionIndex = (expressionIndex + 1) % rigPack.count();
  if (live && activeStage == StageAction::None && !activeGesture) {
    updateLive(esp_timer_get_time(), true);
    paintControl();
  } else {
    changeMode(true);
  }
  Serial.printf("[keshin2d] expression=%u/%u label=%s switch_us=%u\n",
                expressionIndex + 1, rigPack.count(), expressionLabel(),
                unsigned(esp_timer_get_time() - startedUs));
}

bool switchModel(unsigned target, bool form) {
  const unsigned previous = characterIndex;
  const bool previousForm = chibi;
  if (loadCharacter(target, form)) return true;
  ready = loadCharacter(previous, previousForm);
  Serial.println("[keshin2d] model switch failed");
  return false;
}

void switchCharacter() {
  const int64_t startedUs = esp_timer_get_time();
  const unsigned next = (characterIndex + 1) % std::size(characters);
  if (!switchModel(next, false)) return;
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
  const DemoPose rest{{}, live ? expressionIndex : 0};
  const StageFrame frame = activeGesture
      ? gesturePerformance(*activeGesture, elapsedMs, canvas, kArtwork, view, rest, gestures, character, chibi)
      : stageFrame(activeStage, elapsedMs, canvas, rest, stageHands.hand(character), character, view, kArtwork);
  const auto art = artFor(frame.face.rig.stageFace);
  const auto previousArt = artFor(drawnStage.face.rig.stageFace);
  const Rect clip = lastSlot < 0 ? canvas : stageDamage(scene, canvas, drawnStage, frame, previousArt, art);
  if (clip.w && clip.h) {
    paintPose(frame.face.rig, clip, frame.face.expression, frame.camera, frame.wave, art, frame.secondHand);
    metrics.note(nowUs, true);
  }
  drawnStage = frame;
}

const char* menuLabel(const MenuTile& tile) {
  switch (tile.action) {
    case MenuAction::Transform: return chibi ? "Return form" : "Transform";
    case MenuAction::Act: return kStageActions[tile.index + 1].label;
    case MenuAction::Hand: return kGestures[tile.index].label;
    case MenuAction::Color: return kHairColors[tile.index].label;
    case MenuAction::ShowHands: return menu == Menu::MoreHands ? "Previous" : "Hands";
    case MenuAction::ShowMoreHands: return "Next";
    case MenuAction::ShowHair: return "Hair color";
    case MenuAction::Back: return "Back";
  }
  return "";
}

void paintMenuTile(unsigned i, bool pressed = false) {
  const auto& tile = menuLayout.tile(i);
  const Rect box = tile.box;
  auto& lcd = M5.Display;
  const bool transform = tile.action == MenuAction::Transform;
  const bool selected = tile.action == MenuAction::Color && hairHue == kHairColors[tile.index].shift;
  const uint32_t color = pressed ? 0x7275be : (transform ? 0x57518f : (selected ? 0x515572 : kButton));
  lcd.setFont(&fonts::Font2);
  lcd.setTextSize(STACKCHAN_DEVICE_STOPWATCH ? (box.h >= 50 ? 1.45f : 1.2f) : 1.0f);
  lcd.fillRoundRect(box.x, box.y, box.w, box.h, 10, color);
  lcd.setTextColor(kText, color);
  lcd.drawCenterString(menuLabel(tile), box.x + box.w / 2, box.y + (box.h - lcd.fontHeight()) / 2);
}

void showMenu(Menu page) {
  finishStage(esp_timer_get_time(), false);
  menu = page;
  trackedTouch = false;
  auto& lcd = M5.Display;
  menuLayout.build(page, lcd.width(), lcd.height());
  menuPress.reset(M5.Touch.getCount() != 0);
  lcd.startWrite();
  lcd.fillScreen(kBackground);
  if (STACKCHAN_DEVICE_STOPWATCH || page != Menu::Acts) {
    const char* title = page == Menu::Acts ? "Acts" : page == Menu::Hands ? "Hands  1/2" :
        page == Menu::MoreHands ? "Hands  2/2" : "Hair color";
    lcd.setFont(&fonts::Font2);
    lcd.setTextSize(STACKCHAN_DEVICE_STOPWATCH ? 1.55f : 1.0f);
    lcd.setTextColor(kText, kBackground);
    const int titleY = STACKCHAN_DEVICE_STOPWATCH ? (page == Menu::Acts ? 30 : 62) : 16;
    lcd.drawCenterString(title, lcd.width() / 2, titleY);
  }
  for (unsigned i = 0; i < menuLayout.count(); ++i) paintMenuTile(i);
  lcd.setTextSize(1);
  lcd.endWrite();
}

void closeMenu() {
  menu = Menu::Closed;
  M5.Display.fillScreen(kBackground);
  changeMode(live);
}

void startStage(StageAction action, const Gesture* gesture = nullptr) {
  if (stageUsesHand(action) && (chibi || !stageHands.hand(Character(characterIndex)))) {
    gesture = &kGestures[action == StageAction::Wave ? 0 : 4];
  }
  menu = Menu::Closed;
  activeStage = action;
  activeGesture = gesture;
  M5.Display.fillScreen(kBackground);
  paintControl();
  modeStartedUs = esp_timer_get_time();
  lastSlot = -1;
  metrics = {modeStartedUs};
  Serial.printf("[keshin2d] act=%s character=%s\n",
                gesture ? gesture->label : kStageActions[unsigned(action)].id, characters[characterIndex].name);
}

void startForm() {
  formRequestedUs = esp_timer_get_time();
  menu = Menu::Closed;
  changingForm = true;
  formSwapped = false;
  formPose = drawnPose;
  formExpression = live ? expressionIndex : demoExpression;
  lastFormFrameUs = 0;
  M5.Display.fillScreen(kBackground);
  paintControl();
  modeStartedUs = esp_timer_get_time();
}

void updateForm(int64_t nowUs) {
  if (nowUs - lastFormFrameUs < 33333) return;
  lastFormFrameUs = nowUs;
  auto elapsed = uint32_t((nowUs - modeStartedUs) / 1000);
  bool firstNewFrame = false;
  if (!formSwapped && elapsed >= kFormSwapMs) {
    if (!switchModel(characterIndex, !chibi)) {
      changingForm = false;
      if (ready) changeMode(live);
      return;
    }
    formSwapped = true;
    firstNewFrame = true;
    elapsed = kFormSwapMs;
    lastFormFrameUs = esp_timer_get_time();
    modeStartedUs = lastFormFrameUs - kFormSwapMs * 1000LL;
  }
  if (elapsed >= kFormDurationMs) {
    changingForm = false;
    changeMode(live);
    return;
  }
  const auto effect = formEffect(canvas, view, elapsed);
  paintPose(formPose, canvas, formExpression % rigPack.count(), effect.camera, {}, {}, {}, effect.light);
  if (firstNewFrame) {
    Serial.printf("[keshin2d] form_shown=%s release_to_frame_ms=%u\n",
                  chibi ? "chibi" : "regular", unsigned((esp_timer_get_time() - formRequestedUs) / 1000));
  }
}

void pickMenuItem(const MenuTile& tile) {
  switch (tile.action) {
    case MenuAction::Transform: startForm(); break;
    case MenuAction::Act: startStage(StageAction(tile.index + 1)); break;
    case MenuAction::Hand:
      if (gestures.handAt(0)) startStage(StageAction::None, &kGestures[tile.index]);
      break;
    case MenuAction::Color:
      hairHue = kHairColors[tile.index].shift;
      if (hairHue) tintHair(scene, hairPalette, hairHue);
      closeMenu();
      break;
    case MenuAction::ShowHands: showMenu(Menu::Hands); break;
    case MenuAction::ShowMoreHands: showMenu(Menu::MoreHands); break;
    case MenuAction::ShowHair: showMenu(Menu::Hair); break;
    case MenuAction::Back:
      if (menu == Menu::Acts) closeMenu();
      else showMenu(Menu::Acts);
      break;
  }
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
  if (changingForm) return;
  if (menu != Menu::Closed) {
    if (modeClicked) {
      if (menu == Menu::Acts) closeMenu();
      else showMenu(Menu::Acts);
    } else {
      const int previous = menuPress.highlighted();
      const int picked = menuPress.update(menuLayout, M5.Touch.getCount() != 0, touch.x, touch.y);
      const int highlighted = menuPress.highlighted();
      if (picked >= 0) {
        pickMenuItem(menuLayout.tile(unsigned(picked)));
      } else if (previous != highlighted) {
        auto& lcd = M5.Display;
        lcd.startWrite();
        if (previous >= 0) paintMenuTile(unsigned(previous));
        if (highlighted >= 0) paintMenuTile(unsigned(highlighted), true);
        lcd.setTextSize(1);
        lcd.endWrite();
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
  if (modeHeld || (overMode && touch.wasHold())) {
    showMenu(Menu::Acts);
    return;
  }
  if ((overMode && touch.wasClicked()) || modeClicked) {
    changeMode(!live);
    return;
  }
  const bool onAvatar = touch.base_x >= originX && touch.base_x < originX + canvas.w &&
                        touch.base_y >= originY && touch.base_y < originY + canvas.h;
  trackedTouch = M5.Touch.getCount() && touch.isPressed() && onAvatar;
  if (trackedTouch && (!live || activeStage != StageAction::None || activeGesture)) {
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
  if (!models.begin(modelsStart, uintptr_t(modelsEnd) - uintptr_t(modelsStart))) {
    errorScreen("Invalid animation data");
    return;
  }
  if (canvas.w > screenW || canvas.h + kControlsHeight > screenH ||
      (STACKCHAN_DEVICE_STOPWATCH ? screenW != screenH : screenW != 320 || screenH != 240)) {
    errorScreen("Wrong display for this build");
    return;
  }
  originX = ((screenW - canvas.w) / 2) & ~1;
  originY = ((screenH - canvas.h - kControlsHeight) / 2) & ~1;
  buttonY = STACKCHAN_DEVICE_STOPWATCH ? screenH - 32 - kButtonHeight :
      (originY + canvas.h + screenH - kButtonHeight) / 2;
  M5.Display.setFont(&fonts::Font2);
  M5.Display.setTextColor(kText, kBackground);
  M5.Display.drawCenterString("Loading Chiwa", screenW / 2, screenH / 2);
#if !STACKCHAN_DEVICE_STOPWATCH
  dma = static_cast<uint8_t*>(heap_caps_malloc(2 * kDmaBytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
#endif
  const bool memoryReady = reserveStorage();
  if (memoryReady) {
    atlasDone = xSemaphoreCreateBinaryStatic(&atlasDoneStorage);
    if (atlasDone) xTaskCreatePinnedToCore(atlasWorker, "keshin2d-atlas", 4096, nullptr, 1, &atlasTask, 0);
  }
  if (!memoryReady || !loadCharacter(characterIndex, chibi)) {
    free(inflater);
    free(modelData);
    free(featureAtlas);
    free(workspace);
    free(handData);
    free(modelFaceData);
    free(hairPalette);
    M5.Display.fillScreen(kBackground);
    errorScreen("Unable to load live poses");
    return;
  }
  loadStageAssets();
  Serial.printf("[keshin2d] demo_keys=%u rate=%u duration_ms=%u\n",
                demoPack.keyCount(), demoPack.sampleRate(), unsigned(demoPack.durationUs() / 1000));
  renderDone = xSemaphoreCreateBinaryStatic(&renderDoneStorage);
  if (renderDone) xTaskCreatePinnedToCore(renderWorker, "keshin2d-draw", 6144, nullptr, 2, &renderTask, 0);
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
  if (changingForm) {
    updateForm(nowUs);
    delay(1);
    return;
  }
  if (!ready || menu != Menu::Closed) {
    delay(1);
    return;
  }

  const bool acting = activeStage != StageAction::None || activeGesture;
  const auto duration = activeGesture ? activeGesture->duration : stageDuration(activeStage);
  if (acting && (nowUs - modeStartedUs) / 1000 >= duration) {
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
