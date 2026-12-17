#include "oracle_face.h"

#include <Adafruit_GFX.h>
#include <Adafruit_ST7789.h>
#include <SPI.h>
#include <esp_heap_caps.h>
#include <esp_system.h>  // esp_random
#include "oracle_art.h"

#define TFT_CS  D10
#define TFT_RST D9
#define TFT_DC  D8

static Adafruit_ST7789 tft(TFT_CS, TFT_DC, TFT_RST);

static const int16_t SCREEN_W = ORACLE_ART_W;
static const int16_t SCREEN_H = ORACLE_ART_H;

// Full-screen frame buffer; regions are composed here and pushed to the display
static uint16_t* frame = nullptr;

struct MoodBehavior {
  const char* label;
  uint16_t blinkMs;               // duration of one blink
  uint16_t blinkMinGap, blinkMaxGap;
  uint8_t  doubleBlinkPct;
  int8_t   gazeX;                 // max sideways glance, px
  int8_t   gazeMinY, gazeMaxY;    // vertical glance range, px; limited where the drawn pupil is cut off
  float    gazeEase;              // 0-1, how fast the pupils reach a new glance target
  uint16_t gazeMinGap, gazeMaxGap;
  uint8_t  tremble;               // random pupil jitter per frame, px
};

static const MoodBehavior BEHAVIORS[MOOD_COUNT] = {
  { "Thriving",   220, 3000, 6000, 15,  4,  0, 2, 0.10f, 1500, 4000, 0 },
  { "Doing okay", 180, 2000, 5000, 20,  6, -4, 4, 0.20f, 1000, 3500, 0 },
  { "Needs care", 260, 2500, 5000, 10,  5,  0, 3, 0.06f, 2000, 5000, 0 },
  { "Urgent",     120, 4000, 8000,  0,  3, -2, 0, 0.50f, 1500, 3000, 1 },
};

static const uint32_t FRAME_MS        = 20;
static const uint32_t SWITCH_MS       = 400;  // mood change: close, swap art, open
static const uint32_t DOUBLE_BLINK_MS = 250;
static const float    MIN_SQUASH      = 0.1f; // eye height left when fully closed

static Mood mood = MOOD_CALM;
static Mood pendingMood = MOOD_CALM;

static bool     switching = false;   // mid mood change
static Mood     switchFrom = MOOD_CALM;
static uint32_t switchStart = 0;

static bool     blinking = false;
static uint32_t blinkStart = 0, nextBlink = 0;

static float    gazeX = 0, gazeY = 0, gazeTargetX = 0, gazeTargetY = 0;
static uint32_t nextGaze = 0;

static uint32_t lastFrame = 0;

const char* moodLabel(Mood m) {
  return m < MOOD_COUNT ? BEHAVIORS[m].label : "?";
}

// ---------------------------------------------------------------------------
// Pixel helpers

// Mixes two RGB565 colors; t = 0 gives a, 255 gives b.
static inline uint16_t blend565(uint16_t a, uint16_t b, uint8_t t) {
  if (t == 0) return a;
  if (t == 255) return b;
  int ar = a >> 11, ag = (a >> 5) & 63, ab = a & 31;
  int br = b >> 11, bg = (b >> 5) & 63, bb = b & 31;
  int r = ar + ((br - ar) * t) / 255;
  int g = ag + ((bg - ag) * t) / 255;
  int bl = ab + ((bb - ab) * t) / 255;
  return (r << 11) | (g << 5) | bl;
}

static void pushRect(int16_t x, int16_t y, int16_t w, int16_t h) {
  tft.startWrite();
  tft.setAddrWindow(x, y, w, h);
  for (int16_t row = 0; row < h; row++) {
    tft.writePixels(&frame[(y + row) * SCREEN_W + x], w);
  }
  tft.endWrite();
}

// Copies the mood's face art into one box of the frame buffer.
static void restoreFace(const uint16_t* face, const EyeArt& e) {
  for (int16_t row = 0; row < e.h; row++) {
    int32_t i = (e.y + row) * SCREEN_W + e.x;
    memcpy(&frame[i], &face[i], e.w * sizeof(uint16_t));
  }
}

// Draws one eye over whatever face is already in the frame buffer.
// squash: 1 open, MIN_SQUASH closed. gx/gy: pupil offset.
static void composeEye(const EyeArt& e, float squash, int gx, int gy) {
  for (int16_t y = 0; y < e.h; y++) {
    // Blink squashes the eye toward blinkY by sampling rows farther out
    int16_t r = lroundf(e.blinkY + (y - e.blinkY) / squash);
    bool rowInside = r >= 0 && r < e.h;
    int16_t py = r - gy;
    bool pupilRow = rowInside && py >= 0 && py < e.h;
    uint16_t* out = &frame[(e.y + y) * SCREEN_W + e.x];

    for (int16_t x = 0; x < e.w; x++) {
      uint16_t c = out[x];

      if (rowInside) {
        uint8_t o = e.open[r * e.w + x];
        if (o) {
          uint16_t s = e.eye[r * e.w + x];
          int16_t px = x - gx;
          if (pupilRow && px >= 0 && px < e.w) {
            uint8_t pa = e.pupilA[py * e.w + px];
            if (pa) s = blend565(s, e.pupil[py * e.w + px], pa);
          }
          c = blend565(c, s, o);
        }
      }

      uint8_t oa = e.overA[y * e.w + x];
      if (oa) c = blend565(c, e.over[y * e.w + x], oa);
      out[x] = c;
    }
  }
}

// ---------------------------------------------------------------------------
// Animation

// Starts a mood change: a blink that swaps the art while the eyes are shut.
static void startSwitch(Mood next) {
  switchFrom = mood;
  mood = next;
  switching = true;
  switchStart = millis();
  blinking = false;
  // Recenter; the old glance may be out of range for the new pupils
  gazeTargetX = gazeTargetY = 0;
  nextGaze = switchStart + SWITCH_MS + 500;
  Serial.print(F("Face mood: "));
  Serial.println(BEHAVIORS[mood].label);
}

void faceSetMood(Mood next) {
  if (next < MOOD_COUNT) pendingMood = next;
}

// Lid closure for the current regular blink: 0 open, 1 closed.
static float blinkAmount(uint32_t now) {
  if (!blinking) return 0;
  uint32_t elapsed = now - blinkStart;
  uint16_t dur = BEHAVIORS[mood].blinkMs;
  if (elapsed >= dur) {
    blinking = false;
    return 0;
  }
  float t = (float)elapsed / dur;
  return t < 0.5f ? t * 2 : (1 - t) * 2;
}

static void updateBlink(uint32_t now) {
  if (blinking || switching || (int32_t)(now - nextBlink) < 0) return;
  const MoodBehavior& m = BEHAVIORS[mood];
  blinking = true;
  blinkStart = now;
  if (random(100) < m.doubleBlinkPct) {
    nextBlink = now + DOUBLE_BLINK_MS;
  } else {
    nextBlink = now + random(m.blinkMinGap, m.blinkMaxGap);
  }
}

static void updateGaze(uint32_t now) {
  const MoodBehavior& m = BEHAVIORS[mood];
  if ((int32_t)(now - nextGaze) >= 0) {
    if (random(100) < 40) {
      gazeTargetX = 0;
      gazeTargetY = 0;
    } else {
      gazeTargetX = random(-m.gazeX, m.gazeX + 1);
      gazeTargetY = random(m.gazeMinY, m.gazeMaxY + 1);
    }
    nextGaze = now + random(m.gazeMinGap, m.gazeMaxGap);
  }
  gazeX += (gazeTargetX - gazeX) * m.gazeEase;
  gazeY += (gazeTargetY - gazeY) * m.gazeEase;
}

// Mood change frame: crossfades the full face and closes/opens the eyes.
static void drawSwitchFrame(uint32_t now, int gx, int gy) {
  float t = (float)(now - switchStart) / SWITCH_MS;
  if (t >= 1) {
    switching = false;
    t = 1;
  }
  const uint16_t* faceFrom = MOOD_ART[switchFrom].face;
  const uint16_t* faceTo = MOOD_ART[mood].face;
  uint8_t fade = t * 255;
  for (int32_t i = 0; i < SCREEN_W * SCREEN_H; i++) {
    frame[i] = blend565(faceFrom[i], faceTo[i], fade);
  }

  // First half closes the old eyes, second half opens the new ones
  const MoodArt& art = MOOD_ART[t < 0.5f ? switchFrom : mood];
  float lid = t < 0.5f ? t * 2 : (1 - t) * 2;
  float squash = 1 - (1 - MIN_SQUASH) * lid;
  composeEye(art.eyes[0], squash, gx, gy);
  composeEye(art.eyes[1], squash, gx, gy);
  pushRect(0, 0, SCREEN_W, SCREEN_H);
}

static void drawFrame(float lid, int gx, int gy) {
  const MoodArt& art = MOOD_ART[mood];
  float squash = 1 - (1 - MIN_SQUASH) * lid;
  for (const EyeArt& e : art.eyes) {
    restoreFace(art.face, e);
    composeEye(e, squash, gx, gy);
    pushRect(e.x, e.y, e.w, e.h);
  }
}

// Draws the whole face for the current mood with the eyes open.
static void drawFullFace() {
  memcpy(frame, MOOD_ART[mood].face, SCREEN_W * SCREEN_H * sizeof(uint16_t));
  for (const EyeArt& e : MOOD_ART[mood].eyes) composeEye(e, 1, 0, 0);
  pushRect(0, 0, SCREEN_W, SCREEN_H);
}

// ---------------------------------------------------------------------------

bool faceBegin(Mood initial) {
  tft.init(240, 280);
  tft.setRotation(1); // landscape, 280 wide
  tft.fillScreen(ST77XX_BLACK);

  // Prefer PSRAM so Wi-Fi and BLE keep the internal RAM
  size_t bytes = SCREEN_W * SCREEN_H * sizeof(uint16_t);
  frame = (uint16_t*)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (frame == nullptr) frame = (uint16_t*)malloc(bytes);
  if (frame == nullptr) {
    Serial.println(F("Face frame buffer allocation failed; display disabled"));
    return false;
  }

  mood = pendingMood = initial < MOOD_COUNT ? initial : MOOD_CALM;
  randomSeed(esp_random());
  uint32_t now = millis();
  nextBlink = now + 1000;
  nextGaze = now + 1500;
  drawFullFace();
  return true;
}

void faceUpdate() {
  if (frame == nullptr) return;

  uint32_t now = millis();
  if (now - lastFrame < FRAME_MS) return;
  lastFrame = now;

  if (!switching && pendingMood != mood) startSwitch(pendingMood);

  updateBlink(now);
  updateGaze(now);

  // Keep the pupils inside the range where the drawing has no cut-off edge
  const MoodBehavior& m = BEHAVIORS[mood];
  int gx = constrain(lroundf(gazeX), -m.gazeX, m.gazeX);
  int gy = constrain(lroundf(gazeY), m.gazeMinY, m.gazeMaxY);
  if (m.tremble) {
    gx += random(-m.tremble, m.tremble + 1);
    gy += random(-m.tremble, 1); // never down, where the drawn pupil is cut off
  }

  if (switching) {
    drawSwitchFrame(now, gx, gy);
  } else {
    drawFrame(blinkAmount(now), gx, gy);
  }
}
