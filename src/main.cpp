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

#if STACKCHAN_DEVICE_STOPWATCH
#define KESHIN2D_BOARD_ASSET "stopwatch_bin"
#else
#define KESHIN2D_BOARD_ASSET "cores3_bin"
#endif
extern const uint8_t chiwaStart[] asm("_binary_assets_chiwa_" KESHIN2D_BOARD_ASSET "_start");
extern const uint8_t chiwaEnd[] asm("_binary_assets_chiwa_" KESHIN2D_BOARD_ASSET "_end");
extern const uint8_t airoguStart[] asm("_binary_assets_airogu_airogu_" KESHIN2D_BOARD_ASSET "_start");
extern const uint8_t airoguEnd[] asm("_binary_assets_airogu_airogu_" KESHIN2D_BOARD_ASSET "_end");
#undef KESHIN2D_BOARD_ASSET

namespace {
using namespace keshin2d;

struct Character {
  const char* name;
  const uint8_t* start;
  const uint8_t* end;
  TouchMotion motion;
};

const Character characters[] = {
    {"chiwa", chiwaStart, chiwaEnd, kDefaultTouchMotion},
    {"airogu", airoguStart, airoguEnd, kAiroguTouchMotion},
};

constexpr uint32_t kBackground = 0x10111a;
constexpr uint32_t kText = 0xf2eff9;
constexpr uint32_t kButton = 0x303248;
constexpr int kControlsHeight = 32;
constexpr int kButtonWidth = 110;
constexpr int kButtonGap = 8;
constexpr int kButtonHeight = 26;
constexpr unsigned kLiveFps = STACKCHAN_DEVICE_STOPWATCH ? 30 : 60;
constexpr unsigned kDemoFps = 30;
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

bool openPack(const Character& character) {
  return pack.begin(character.start, uintptr_t(character.end) - uintptr_t(character.start)) &&
         rigPack.begin(pack);
}

bool decodeScene(const Character& character) {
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
};

RenderJob upperJob{};

void renderTile(const RenderJob& job, uint8_t* tile) {
  if (!tile) {
    drawRig(scene, canvas, job.clip, liveFrame, faceStencil,
            job.features, job.expression, job.overlay, job.pose);
    return;
  }
  auto* pixels = reinterpret_cast<uint16_t*>(tile);
  auto* mask = tile + canvas.w * kTileRows * 2;
  const Rect clip = job.clip;
  for (int y = clip.y; y < clip.y + clip.h; y += kTileRows) {
    const int h = std::min(kTileRows, clip.y + clip.h - y);
    const Rect band{clip.x, y, clip.w, h};
    drawRig(scene, canvas, band, pixels, mask, job.features, job.expression, job.overlay, job.pose, y);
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

void paintPose(RigPose pose, Rect clip, unsigned expression) {
  if (clip.w <= 0 || clip.h <= 0) return;
  const unsigned overlay = rigPack.expression(expression).browOverlay;
  const auto* face = allFeatures + expression * (scene.featureBytes() / 2);
  RenderJob job{pose, clip, face, expression, overlay};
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

void changeMode(bool useLive) {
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
  if (live) {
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

bool hitButton(const m5::Touch_Class::touch_detail_t& touch, int x) {
  return touch.base_x >= x && touch.base_x < x + kButtonWidth &&
         touch.x >= x && touch.x < x + kButtonWidth &&
         touch.base_y >= buttonY && touch.base_y < buttonY + kButtonHeight &&
         touch.y >= buttonY && touch.y < buttonY + kButtonHeight;
}

void pollInput(int64_t nowUs) {
  if (nowUs - lastInputUs < 5000) return;
  lastInputUs = nowUs;
  M5.update();
  const auto touch = M5.Touch.getDetail();
  const bool overMode = hitButton(touch, buttonX);
  const bool overFace = hitButton(touch, faceButtonX);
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
  if ((overMode && touch.wasClicked()) || (STACKCHAN_DEVICE_STOPWATCH && M5.BtnA.wasPressed())) {
    changeMode(!live);
    return;
  }
  const bool onAvatar = touch.base_x >= originX && touch.base_x < originX + canvas.w &&
                        touch.base_y >= originY && touch.base_y < originY + canvas.h;
  trackedTouch = M5.Touch.getCount() && touch.isPressed() && onAvatar;
  if (trackedTouch && !live) {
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
  const int64_t slot = (nowUs - modeStartedUs) * (live ? kLiveFps : kDemoFps) / 1000000;
  if (slot > lastSlot) {
    if (slot > lastSlot + 1) metrics.skipped += slot - lastSlot - 1;
    if (live) {
      updateLive(nowUs);
    } else {
      updateDemo(nowUs);
    }
    lastSlot = slot;
  }
  metrics.report(esp_timer_get_time());
  delay(1);
}
