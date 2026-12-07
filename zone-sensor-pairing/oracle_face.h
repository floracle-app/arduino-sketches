// Animated oracle face on the Adafruit 1.69" 280x240 ST7789 display.
// Wiring: CS -> D10, RST -> D9, DC -> D8, SCK -> D13, SI -> D11.
//
// Adapted from blinkingeyes/blinkingeyes.ino. The art in oracle_art.h is a copy of
// blinkingeyes/oracle_art.h; tools/make_oracle_art.py writes both.

#pragma once
#include <stdint.h>

// Ordered best to worst zone health. Order matches MOOD_ART in oracle_art.h.
enum Mood : uint8_t { MOOD_THRIVING, MOOD_CALM, MOOD_UNEASY, MOOD_URGENT, MOOD_COUNT };

// Starts the display and draws the face. Returns false if the frame buffer could not
// be allocated; the other face functions then do nothing.
bool faceBegin(Mood initial);

// Advances the animation. Call every loop(); draws at most one frame every 20 ms.
void faceUpdate();

// Requests a mood. The face blinks into it on the next frame, or after a mood change
// already in progress finishes. Call only from the task that calls faceUpdate().
void faceSetMood(Mood next);

const char* moodLabel(Mood m);
