// WLED usermod: MagicBand+ looks as separate effects, and a "magicband" palette.
//
// The band has five LEDs: center, top right, bottom right, bottom left, top left.
// Solid and Chase repeat the five band LEDs along the segment.
// Twinkle, Candle, Wand, Dot, Gradient, and stepped Color Mix give every pixel its own clock. Pixel i still takes the
// colour of band LED i % 5, so a five-colour strobe keeps those colours.
// On a long strip Twinkle staggers its pixels and varies each flash, so the strip does not pulse as one.
// Ring shows, where the center plays against the ring, put the center on the pixels set as
// "center" in the usermod settings and the ring on the rest. The effect picks from its own values.
// A look can also give each segment a role: outer or inner walks five colors on a chase and
// splits center from ring on a ring show; a LED index paints that one band LED.
// Stepped Color Mix, Dot, and Gradient still clock every pixel, and use the bound LED for that pixel's step.
// A Gradient with offset 0 is a color loop and paints one shared color.
// A Color Mix that moves with offset 0-5 is a chase and repeats the five band LEDs.
//
// Sliders take the packet's own bytes, so a rule can copy a byte straight into one.
//
// "magicband" palette: the first five bytes of the segment's colors are palette numbers, not a color.
//   col: [[led0, led1, led2], [led3, led4, unused], [unused, unused, unused]]
// 0-29 is a color, 31 a random one. 32 and up means "not given": that LED repeats the one before it.
#include "wled.h"
#include "mb_fx.h"

namespace {

const char PALETTE_NAME[] PROGMEM = "magicband";
const char PALETTE_LABEL[] PROGMEM = "5 color bytes";
constexpr uint8_t RANDOM = 31;

// Strip pixels that act as the band's center LED in ring shows. Equal values turn the split off.
uint16_t centerStart = 48, centerStop = 94;

// Per WLED segment id. 0 walks the band, 1 is outer, 2 is inner, 3+n is band LED n.
constexpr uint8_t ROLE_WALK = 0, ROLE_OUTER = 1, ROLE_INNER = 2, ROLE_LED = 3;
uint8_t segRole[MAX_NUM_SEGMENTS];

// Show window from the packet timing bytes. plays 0 and duration 0 leave the look up until the next packet.
uint8_t showPlays = 0, showFrame = 0, showFade = 0, showHold = 0, showDelay = 0;
uint32_t showDuration = 0;                               // on-time in ms when a duration window is active
bool showFrameKnown = false, showArmed = false;
uint32_t showAt = 0;
constexpr uint8_t MB_LOOKS = 11;                         // chase through solid, one block of effect ids
constexpr uint8_t STRIP_PEAK = 200;                      // long-strip peak for pulse, mix, and twinkle
constexpr uint8_t BUILTIN_95 = 0x95;                     // 4895 dim/strobe, posted as magicband.builtin
// The 4895 strobe program 5B F0 FB 14 as posted to Heartbeat. No captured 4894 program uses this peak.
constexpr uint8_t STROBE_PERIOD = 0x80, STROBE_PEAK = 0xFB, STROBE_WIDTH = 0x14;
uint8_t builtinLook = 0;
bool reduceAnim = false;

void clearRoles() { memset(segRole, 0, sizeof(segRole)); }

void clearShow() {
  showPlays = showFrame = showFade = showHold = showDelay = 0;
  showDuration = 0;
  showFrameKnown = showArmed = false;
}

uint16_t frameMsOf(uint8_t code) {
  static const uint16_t MS[4] = {50, 100, 250, 500};
  return MS[code & 3];
}

uint16_t quarterMs(uint8_t code) {
  static const uint16_t MS[4] = {0, 500, 1000, 2000};
  return MS[code & 3];
}

// Decode v0/v1, then let explicit fields override. Values are clamped at this ingress.
void readShowTiming(JsonObjectConst mb) {
  if (mb["v1"].is<int>()) {
    const uint8_t v1 = (uint8_t)constrain(mb["v1"].as<int>(), 0, 255);
    if (v1 == 0) {                                         // special case: 100 ms, 1 play, no fade
      showFrame = 1; showFade = 0; showPlays = 1;
    } else {
      showFrame = v1 >> 6;
      showFade = (v1 >> 4) & 3;
      showPlays = v1 & 0x0F;
      if (!showPlays) showPlays = 1;
    }
    showFrameKnown = true;
  }
  if (mb["v0"].is<int>()) {
    const uint8_t v0 = (uint8_t)constrain(mb["v0"].as<int>(), 0, 255);
    showHold = v0 >> 6;
    showDelay = v0 & 0x3F;
  }
  if (mb["plays"].is<int>()) {
    const int plays = mb["plays"].as<int>();
    showPlays = plays <= 0 ? 0 : (uint8_t)constrain(plays, 1, 15);
  }
  if (mb["frame"].is<int>()) {
    showFrame = (uint8_t)constrain(mb["frame"].as<int>(), 0, 3);
    showFrameKnown = true;
  }
  if (mb["fade"].is<int>()) showFade = (uint8_t)constrain(mb["fade"].as<int>(), 0, 3);
  if (mb["hold"].is<int>()) showHold = (uint8_t)constrain(mb["hold"].as<int>(), 0, 3);
  if (mb["delay"].is<int>()) showDelay = (uint8_t)constrain(mb["delay"].as<int>(), 0, 63);
  if (mb["duration"].is<int>()) {
    const int duration = mb["duration"].as<int>();
    showDuration = duration <= 0 ? 0 : (uint32_t)duration; // ms; 0 leaves the look up
  }
  showArmed = false;
}

// Brightness of the show window: delay, then the on-time, then fade to black.
// A duration window uses duration ms and ignores plays and hold. Otherwise the plays window applies.
uint8_t showGain(uint32_t now) {
  if (!showDuration && !showPlays) return 255;
  if (!showArmed) { showAt = now; showArmed = true; }
  const uint32_t elapsed = now - showAt;
  const uint32_t delay = (uint32_t)showDelay * 20u;
  if (elapsed < delay) return 0;
  const uint32_t t = elapsed - delay;
  const uint32_t run = showDuration ? showDuration
    : 30u * frameMsOf(showFrame) * showPlays + quarterMs(showHold);
  const uint16_t fade = quarterMs(showFade);
  if (t < run) return 255;
  if (!fade || t - run >= fade) return 0;
  return (uint8_t)(255u - (t - run) * 255u / fade);
}

uint8_t effectFrame(mb::Kind kind, const mb::Params &p) {
  if (showFrameKnown) return showFrame;
  if (kind == mb::CHASE || kind == mb::TWINKLE) return p.c3 & 3;
  if (kind == mb::COLOR_MIX || kind == mb::GRADIENT) return p.c2 & 3;
  return 0;                                                // pulse and the other looks default to 50 ms
}

mb::RGB scaleRGB(mb::RGB c, uint8_t s) {
  return {(uint8_t)((uint16_t)c.r * s / 255), (uint8_t)((uint16_t)c.g * s / 255), (uint8_t)((uint16_t)c.b * s / 255)};
}

// Peak and show window. Pulse, mix, and twinkle stay under full duty on a strip longer than five LEDs.
uint8_t paintGain(mb::Kind kind) {
  uint8_t gain = showGain(strip.now);
  if (SEGLEN > mb::LEDS && (kind == mb::PULSE || kind == mb::COLOR_MIX || kind == mb::TWINKLE))
    gain = (uint8_t)((uint16_t)gain * STRIP_PEAK / 255);
  return gain;
}

// 4895 level. The 500 ms strobe cuts on for one frame and off for three. Other 4895 looks cut on and fade out.
uint8_t dimLevel(const mb::Params &p, uint32_t base) {
  const uint16_t frame = frameMsOf(p.fr);
  const uint32_t elapsed = strip.now - base;
  const uint32_t cycle = 30u * frame;
  if (p.fr == 3 && p.ix >= 0x80 && p.c1 < 0x80)          // 500 ms frames: about 500 ms on, 1500 ms off
    return (elapsed / frame) % 4u == 0 ? 255 : 0;
  const uint32_t t = elapsed % cycle;                    // cuts on, fades out across the 30-frame loop
  return (uint8_t)(255u - t * 255u / cycle);
}

// Role of the segment being drawn. Unknown ids walk the band.
uint8_t currentRole() {
  const uint8_t id = strip.getCurrSegmentId();
  return id < MAX_NUM_SEGMENTS ? segRole[id] : ROLE_WALK;
}

// Band LED a bound segment follows, or -1 when the segment walks the band.
int boundLed(uint8_t role) {
  return role >= ROLE_LED && role < ROLE_LED + mb::LEDS ? role - ROLE_LED : -1;
}

bool roleIs(const char *role, const char *name) { return role && strncmp(role, name, 16) == 0; }

// Accept a LED index, a zone name, or a corner / band name. Anything else walks the band.
uint8_t parseRole(JsonVariantConst v) {
  if (v.is<int>()) {
    const int n = v.as<int>();
    return n >= 0 && n < mb::LEDS ? (uint8_t)(ROLE_LED + n) : ROLE_WALK;
  }
  const char *role = v.as<const char *>();
  if (!role || !role[0] || roleIs(role, "all") || roleIs(role, "walk")) return ROLE_WALK;
  if (roleIs(role, "outer")) return ROLE_OUTER;
  // "center" is the inner zone: chase walks five colors, a ring show uses the center LED.
  if (roleIs(role, "inner") || roleIs(role, "center")) return ROLE_INNER;
  if (roleIs(role, "topRight") || roleIs(role, "band1") || roleIs(role, "1")) return ROLE_LED + 1;
  if (roleIs(role, "bottomRight") || roleIs(role, "band2") || roleIs(role, "2")) return ROLE_LED + 2;
  if (roleIs(role, "bottomLeft") || roleIs(role, "band3") || roleIs(role, "3")) return ROLE_LED + 3;
  if (roleIs(role, "topLeft") || roleIs(role, "band4") || roleIs(role, "4")) return ROLE_LED + 4;
  if (roleIs(role, "band0") || roleIs(role, "0")) return ROLE_LED;
  return ROLE_WALK;
}

const char *roleName(uint8_t role) {
  if (role == ROLE_OUTER) return "outer";
  if (role == ROLE_INNER) return "inner";
  if (role == ROLE_LED) return "0";
  if (role == ROLE_LED + 1) return "1";
  if (role == ROLE_LED + 2) return "2";
  if (role == ROLE_LED + 3) return "3";
  if (role == ROLE_LED + 4) return "4";
  return "all";
}

// Color index for a twinkle or wand pixel. A bound LED uses that LED. Outer stays on the ring, inner on the center.
uint8_t strobeLed(unsigned i) {
  const uint8_t role = currentRole();
  const int led = boundLed(role);
  if (led >= 0) return (uint8_t)led;
  if (role == ROLE_INNER) return 0;
  if (role == ROLE_OUTER) return 1;
  return (uint8_t)(i % mb::LEDS);
}

struct Data { mb::State state; uint8_t roll[mb::LEDS]; bool freeSpark; uint16_t twinkleCount; };
struct PixelTwinkle { float spark; uint8_t wait; mb::RGB from, to; };
static_assert(sizeof(mb::StripSpark) <= sizeof(PixelTwinkle), "StripSpark shares the PixelTwinkle buffer");

uint32_t toColor(mb::RGB c) { return RGBW32(c.r, c.g, c.b, 0); }
mb::RGB toRGB(uint32_t c) { return {R(c), G(c), B(c)}; }

// WLED show() applies color gamma to the frame buffer. Inverse-gamma MagicBand pixels so dim steps survive that.
uint32_t paintColor(uint32_t c) { return gamma32inv(c); }
uint32_t paintColor(mb::RGB c) { return paintColor(toColor(c)); }

int paletteSlot() {
  for (size_t i = 0; i < usermodPalettes.size(); i++) if (usermodPalettes[i].name == PALETTE_NAME) return i;
  return -1;
}

// Fill p.led and p.stops from the segment's colors and palette.
void readColors(mb::Params &p, const uint8_t *roll) {
  const int slot = paletteSlot();
  if (slot >= 0 && SEGMENT.palette == WLED_USERMOD_PALETTE_ID_BASE - slot) {
    // Read colors[] and not SEGCOLOR(): a transition would blend the numbers into nonsense.
    const uint32_t a = SEGMENT.colors[0], b = SEGMENT.colors[1];
    const uint8_t index[mb::LEDS] = {R(a), G(a), B(a), R(b), G(b)};
    mb::RGB last = {255, 255, 255};
    p.stops = 0;
    for (uint8_t i = 0; i < mb::LEDS; i++) {
      if (index[i] < 32) {
        const uint8_t n = index[i] == RANDOM ? roll[i] : index[i];
        last = n < 30 ? mb::PALETTE[n] : mb::RGB{255, 255, 255};
        p.stops = i + 1;
      }
      p.led[i] = last;
    }
    if (!p.stops) p.stops = 1;
    return;
  }
  const mb::RGB c0 = toRGB(SEGCOLOR(0)), c1 = toRGB(SEGCOLOR(1)), c2 = toRGB(SEGCOLOR(2));
  if (SEGMENT.palette > 5) {                               // any other palette: five evenly spaced samples
    for (uint8_t i = 0; i < mb::LEDS; i++) p.led[i] = toRGB(SEGMENT.color_from_palette(i * 51, false, true, 255));
    p.stops = mb::LEDS;
  } else if (SEGMENT.palette == 2) {                       // * Color 1
    for (mb::RGB &c : p.led) c = c0;
    p.stops = 1;
  } else {                                                 // center = color 1, ring = color 2
    p.led[0] = c0;
    for (uint8_t i = 1; i < mb::LEDS; i++) p.led[i] = c1;
    p.stops = 2;
    if (SEGMENT.palette >= 4 && SEGCOLOR(2)) { p.led[2] = c2; p.stops = 3; }
  }
}

Data *begin(mb::Params &p) {
  if (!SEGENV.allocateData(sizeof(Data))) return nullptr;
  Data *d = reinterpret_cast<Data *>(SEGENV.data);
  if (SEGENV.call == 0) {
    memset(d, 0, sizeof(Data));
    // Bound segments share one sequence so two copies of the same LED stay together.
    const bool shared = currentRole() != ROLE_WALK;
    d->state.rng = shared ? 0x4D42u : hw_random();
    for (uint8_t i = 0; i < mb::LEDS; i++) d->roll[i] = shared ? (uint8_t)((i * 5u + 3u) % 28u) : hw_random8(28);
  }
  p.sx = SEGMENT.speed;   p.ix = SEGMENT.intensity;
  p.c1 = SEGMENT.custom1; p.c2 = SEGMENT.custom2; p.c3 = SEGMENT.custom3;
  p.o1 = SEGMENT.check1;  p.o2 = SEGMENT.check2;  p.o3 = SEGMENT.check3;
  p.fr = 0;
  readColors(p, d->roll);
  return d;
}

// Paint one band frame onto the segment: one bound LED, a zone, or the repeating five.
void paintBand(const mb::RGB *led, bool ring, uint8_t gain, bool zone = false) {
  mb::RGB lit[mb::LEDS];
  for (uint8_t i = 0; i < mb::LEDS; i++) lit[i] = scaleRGB(led[i], gain);
  const uint8_t role = currentRole();
  const int ledIndex = boundLed(role);
  if (ledIndex >= 0) {
    SEGMENT.fill(paintColor(lit[ledIndex]));
    return;
  }
  // A five-pixel strip is the band itself: pixel 0 is the center, pixels 1-4 are the ring.
  if (strip.getLengthTotal() == mb::LEDS) {
    for (unsigned i = 0; i < SEGLEN; i++) {
      const unsigned at = SEGMENT.start + i * SEGMENT.groupLength();
      if (at < mb::LEDS) SEGMENT.setPixelColor(i, paintColor(lit[at]));
    }
    return;
  }
  if (role == ROLE_OUTER || role == ROLE_INNER) {
    if (ring || zone) {
      SEGMENT.fill(paintColor(lit[role == ROLE_INNER ? 0 : 1]));
      return;
    }
    ring = false;                                            // chase walks all five along this segment
  }
  for (unsigned i = 0; i < SEGLEN; i++) {
    unsigned n = i % mb::LEDS;
    if (ring) {
      const unsigned at = SEGMENT.start + i * SEGMENT.groupLength();
      n = at >= centerStart && at < centerStop ? 0 : 1 + i % (mb::LEDS - 1);
    }
    SEGMENT.setPixelColor(i, paintColor(lit[n]));
  }
}

template <mb::Kind KIND> void mode_mb() {
  mb::Params p;
  Data *d = begin(p);
  if (!d) { SEGMENT.fill(paintColor(SEGCOLOR(0))); return; }
  p.fr = effectFrame(KIND, p);
  if (reduceAnim && KIND == mb::TWINKLE) p.sx = (uint8_t)(p.sx * 2u / 3u);
  mb::RGB led[mb::LEDS];
  mb::Fx(p, d->state, strip.now).draw(KIND, led);
  if (KIND == mb::HEARTBEAT && builtinLook == BUILTIN_95) {
    const uint8_t level = dimLevel(p, d->state.base);
    for (uint8_t i = 0; i < mb::LEDS; i++) led[i] = scaleRGB(p.led[i], level);
  }
  paintBand(led, centerStop > centerStart && mb::Fx::isRing(KIND, p), paintGain(KIND), KIND == mb::TWINKLE);
}

uint32_t hash32(uint32_t x) {
  x ^= x >> 16; x *= 0x45D9F3Bu; x ^= x >> 16; x *= 0x45D9F3Bu; return x ^ (x >> 16);
}

// Seed base for the segment being drawn, so pixel i of one segment does not copy pixel i of another.
uint32_t segmentSeed() {
  return hash32(((uint32_t)strip.getCurrSegmentId() << 16) | SEGMENT.start);
}

// Stepped Color Mix: every pixel mixes on its own clock. Ring fades, moving chases, and a five-pixel band
// keep the grouped look.
void mode_mb_mix() {
  mb::Params p;
  Data *d = begin(p);
  if (!d) { SEGMENT.fill(paintColor(SEGCOLOR(0))); return; }
  p.fr = effectFrame(mb::COLOR_MIX, p);
  mb::Fx fx(p, d->state, strip.now);
  if (strip.getLengthTotal() == mb::LEDS || mb::Fx::isRing(mb::COLOR_MIX, p) || mb::Fx::isMixChase(p)) {
    mb::RGB led[mb::LEDS];
    fx.draw(mb::COLOR_MIX, led);
    paintBand(led, centerStop > centerStart && mb::Fx::isRing(mb::COLOR_MIX, p), paintGain(mb::COLOR_MIX));
    return;
  }
  mb::RGB held[mb::LEDS];
  fx.draw(mb::COLOR_MIX, held);                            // hold the band frame, then mix each pixel from that time
  const uint32_t heldAt = fx.heldAt();
  const uint16_t holdMs = frameMsOf(p.fr);
  const uint32_t fadeTo = fx.fadeTarget();
  const bool fade = fx.smoothFade(mb::COLOR_MIX) && strip.now > heldAt;
  const float t = fade ? (float)(strip.now - heldAt) / (float)holdMs : 0;
  const uint8_t gain = paintGain(mb::COLOR_MIX);
  const uint32_t seedBase = segmentSeed();
  for (unsigned i = 0; i < SEGLEN; i++) {
    uint8_t ledIndex = strobeLed(i);
    if (p.o1) ledIndex = (uint8_t)((ledIndex + fx.spinStep()) % mb::LEDS);
    const uint32_t seed = hash32(seedBase + i + 1);
    const uint8_t phase = (uint8_t)seed;
    mb::RGB c = fx.colorMixAt(heldAt, ledIndex, phase, seed);
    if (t > 0 && t < 1) c = mb::Fx::blend(c, fx.colorMixAt(fadeTo, ledIndex, phase, seed), t);
    SEGMENT.setPixelColor(i, paintColor(scaleRGB(c, gain)));
  }
}

// Dot: every pixel flashes on its own clock. A five-pixel band keeps the grouped chase.
void mode_mb_dot() {
  mb::Params p;
  Data *d = begin(p);
  if (!d) { SEGMENT.fill(paintColor(SEGCOLOR(0))); return; }
  p.fr = effectFrame(mb::DOT, p);
  mb::Fx fx(p, d->state, strip.now);
  if (strip.getLengthTotal() == mb::LEDS) {
    mb::RGB led[mb::LEDS];
    fx.draw(mb::DOT, led);
    paintBand(led, false, paintGain(mb::DOT));
    return;
  }
  mb::RGB held[mb::LEDS];
  fx.draw(mb::DOT, held);                                  // hold the band frame, then step each pixel from that time
  const uint32_t heldAt = fx.heldAt();
  const uint8_t gain = paintGain(mb::DOT);
  const uint32_t seedBase = segmentSeed();
  for (unsigned i = 0; i < SEGLEN; i++) {
    const uint8_t ledIndex = strobeLed(i);
    const uint8_t phase = (uint8_t)hash32(seedBase + i + 1);
    const mb::RGB c = fx.dotAt(heldAt, ledIndex, phase);
    SEGMENT.setPixelColor(i, paintColor(scaleRGB(c, gain)));
  }
}

// Gradient: every pixel walks the gradient on its own clock. A zero offset is a color loop, where all
// five band LEDs share one color, so it and a five-pixel band keep the grouped look.
void mode_mb_gradient() {
  mb::Params p;
  Data *d = begin(p);
  if (!d) { SEGMENT.fill(paintColor(SEGCOLOR(0))); return; }
  p.fr = effectFrame(mb::GRADIENT, p);
  mb::Fx fx(p, d->state, strip.now);
  // Color loop packets also set Move, which changes nothing while every LED matches.
  if (strip.getLengthTotal() == mb::LEDS || p.ix == 0) {
    mb::RGB led[mb::LEDS];
    fx.draw(mb::GRADIENT, led);
    paintBand(led, false, paintGain(mb::GRADIENT));
    return;
  }
  mb::RGB held[mb::LEDS];
  fx.draw(mb::GRADIENT, held);                             // hold the band frame, then walk each pixel from that time
  const uint32_t heldAt = fx.heldAt();
  const uint16_t holdMs = frameMsOf(p.fr);
  const uint32_t fadeTo = fx.fadeTarget();
  const bool fade = fx.smoothFade(mb::GRADIENT) && strip.now > heldAt;
  const float t = fade ? (float)(strip.now - heldAt) / (float)holdMs : 0;
  const uint8_t gain = paintGain(mb::GRADIENT);
  const uint32_t seedBase = segmentSeed();
  for (unsigned i = 0; i < SEGLEN; i++) {
    uint8_t ledIndex = strobeLed(i);
    if (p.o1) ledIndex = (uint8_t)((ledIndex + fx.spinStep()) % mb::LEDS);
    const uint32_t seed = hash32(seedBase + i + 1);
    const uint8_t phase = (uint8_t)seed;
    mb::RGB c = fx.gradientAt(heldAt, ledIndex, phase, seed);
    if (t > 0 && t < 1) c = mb::Fx::blend(c, fx.gradientAt(fadeTo, ledIndex, phase, seed), t);
    SEGMENT.setPixelColor(i, paintColor(scaleRGB(c, gain)));
  }
}

// Fill params the same way begin() does, after the caller has allocated and seeded Data.
void fillParams(mb::Params &p, Data *d) {
  p.sx = SEGMENT.speed;   p.ix = SEGMENT.intensity;
  p.c1 = SEGMENT.custom1; p.c2 = SEGMENT.custom2; p.c3 = SEGMENT.custom3;
  p.o1 = SEGMENT.check1;  p.o2 = SEGMENT.check2;  p.o3 = SEGMENT.check3;
  p.fr = effectFrame(mb::TWINKLE, p);
  readColors(p, d->roll);
}

// Twinkle and Candle: one clock per segment pixel. Falls back to the five-LED band if RAM is short.
void mode_mb_twinkle() {
  const size_t need = sizeof(Data) + sizeof(PixelTwinkle) * SEGLEN;
  if (!SEGENV.allocateData(need)) {
    mode_mb<mb::TWINKLE>();
    return;
  }
  Data *d = reinterpret_cast<Data *>(SEGENV.data);
  PixelTwinkle *pix = reinterpret_cast<PixelTwinkle *>(SEGENV.data + sizeof(Data));
  const bool band = strip.getLengthTotal() == mb::LEDS;    // a five-pixel strip keeps the band's own twinkle
  const bool freeSpark = !band && !SEGMENT.check2;
  const bool reset = SEGENV.call == 0 || d->twinkleCount != SEGLEN || d->freeSpark != freeSpark;
  if (reset) {
    memset(SEGENV.data, 0, need);
    const bool shared = currentRole() != ROLE_WALK;
    // On a long strip every segment gets its own sequence, so neighbouring bound segments flash apart.
    if (shared && band) d->state.rng = 0x4D42u;
    else d->state.rng = ((uint64_t)hash32(strip.getCurrSegmentId() + 1u) << 32) | hw_random();
    for (uint8_t i = 0; i < mb::LEDS; i++) d->roll[i] = shared ? (uint8_t)((i * 5u + 3u) % 28u) : hw_random8(28);
    d->twinkleCount = SEGLEN;
    d->freeSpark = freeSpark;
  }
  mb::Params p;
  fillParams(p, d);
  if (reduceAnim) p.sx = (uint8_t)(p.sx * 2u / 3u);
  mb::Fx fx(p, d->state, strip.now);                       // decay steps on the band frame, then blends to now
  if (freeSpark) {
    // Long-strip twinkle: each pixel runs freely between band frames, with its own start, fade, and rest.
    mb::StripSpark *sparks = reinterpret_cast<mb::StripSpark *>(SEGENV.data + sizeof(Data));
    const mb::SparkTiming timing = fx.sparkTiming();
    const float elapsed = fx.sparkElapsed();
    const uint8_t gain = paintGain(mb::TWINKLE);
    for (unsigned i = 0; i < SEGLEN; i++) {
      if (reset) fx.primeSpark(sparks[i], timing);
      const mb::RGB c = fx.stepSpark(sparks[i], timing, elapsed, p.led[strobeLed(i)]);
      SEGMENT.setPixelColor(i, paintColor(scaleRGB(c, gain)));
    }
    return;
  }
  uint16_t ms = 0;
  uint8_t due = fx.twinkleFrames(ms, band);
  if (reset) {
    for (unsigned i = 0; i < SEGLEN; i++) {
      pix[i].to = fx.stepTwinkle(pix[i].spark, pix[i].wait, p.led[strobeLed(i)]);
      pix[i].from = pix[i].to;
    }
  }
  while (due--) {
    for (unsigned i = 0; i < SEGLEN; i++) {
      pix[i].from = pix[i].to;
      pix[i].to = fx.stepTwinkle(pix[i].spark, pix[i].wait, p.led[strobeLed(i)]);
    }
  }
  const float t = fx.twinkleBlend(ms);
  const uint8_t gain = paintGain(mb::TWINKLE);
  for (unsigned i = 0; i < SEGLEN; i++) {
    const mb::RGB c = mb::Fx::blend(pix[i].from, pix[i].to, t);
    SEGMENT.setPixelColor(i, paintColor(scaleRGB(c, gain)));
  }
}

// Static band colors. Inner and outer fill like a ring look. Bound LEDs fill. Role all repeats the five.
void mode_mb_solid() {
  mb::Params p;
  if (!begin(p)) { SEGMENT.fill(paintColor(SEGCOLOR(0))); return; }
  const uint8_t role = currentRole();
  const bool ring = role == ROLE_OUTER || role == ROLE_INNER;
  paintBand(p.led, ring, showGain(strip.now));
}

// CD07 wand strobe: every pixel flashes on its own clock. The character is a guess, to tune beside a wand.
void mode_mb_wand() {
  mb::Params p;
  if (!begin(p)) { SEGMENT.fill(paintColor(SEGCOLOR(0))); return; }
  const uint32_t base = 1600 - p.sx * 6, tail = 20 + p.ix * 4;
  const uint32_t seedBase = segmentSeed();
  for (unsigned i = 0; i < SEGLEN; i++) {
    const uint32_t seed = hash32(seedBase + i + 1), slot = base * (180 + (seed & 0x7F)) / 256 + 1;
    const uint32_t at = strip.now + (seed >> 8) % slot, r = hash32(seed + at / slot), in = at % slot;
    const uint32_t start = (r >> 8) % (slot / 2 + 1);
    uint32_t level = p.c1;
    if ((r & 0xFF) <= p.c2 && in >= start && in - start < tail) level = max<uint32_t>(level, 255 - (in - start) * 255 / tail);
    if (level > 255) level = 255;
    level = level * showGain(strip.now) / 255;
    SEGMENT.setPixelColor(i, paintColor(color_blend(BLACK, toColor(p.led[strobeLed(i)]), level)));
  }
}

const char D_CHASE[]     PROGMEM = "MB Chase@Step time,Brightness,,,Band frame,Shuffle;!,!,!;!;1;sx=32,ix=127,c3=1,o1=0";
const char D_MIX[]       PROGMEM = "MB Color Mix@Period,Offset per LED,Step time,Band frame,Wave,Move,Reverse,Fast;!,!,!;!;1;sx=15,ix=0,c1=32,c2=1,c3=5,o1=0,o2=0,o3=0";
const char D_TWINKLE[]   PROGMEM = "MB Twinkle@Chance,Decay,,,Band frame,Smooth,Candle;!,!,!;!;1;sx=25,ix=2,c3=0,o1=0,o2=0";
const char D_SHIMMER[]   PROGMEM = "MB Shimmer@Period,LEDs A,LEDs B;!,!,!;!;1;sx=2,ix=41,c1=21";
const char D_HEARTBEAT[] PROGMEM = "MB Heartbeat@Period,Peak,Width,,Wave,Soft;!,!,!;!;1;sx=7,ix=49,c1=52,c3=5,o1=0";
const char D_PULSE[]     PROGMEM = "MB Pulse@Period,Low level,Skew,Phase,Wave,Once,Reverse,Fast;!,!,!;!;1;sx=10,ix=0,c1=64,c2=0,c3=5,o1=0,o2=0,o3=0";
const char D_ALTERNATE[] PROGMEM = "MB Alternate@Period,Low level,,,Wave,,Reverse,Fast;!,!,!;!;1;sx=3,ix=0,c3=2,o2=0,o3=0";
const char D_GRADIENT[]  PROGMEM = "MB Gradient@Period,Offset per LED,Gradient,Band frame,Wave,Move,Smooth,Reverse;!,!,!;!;1;sx=20,ix=0,c1=128,c2=1,c3=6,o1=0,o2=1,o3=0";
const char D_DOT[]       PROGMEM = "MB Dot@Steps,Spacing;!,!,!;!;1;sx=3,ix=64";
const char D_WAND[]      PROGMEM = "MB Wand@Rate,Tail,Glow,Density;!,!,!;!;1;sx=190,ix=60,c1=0,c2=170";
const char D_SOLID[]     PROGMEM = "MB Solid@;!,!,!;!;1";

// WLED keeps o1-o3 when a post leaves them out, so one look's option would carry into the next
// (Pulse "Once" becomes Chase "Shuffle"). Put each omitted option back to the effect's default.
void resetOmittedOptions(JsonObject elem, Segment &seg) {
  if (elem["o1"].isNull()) seg.check1 = extractModeDefaults(seg.mode, "o1") > 0;
  if (elem["o2"].isNull()) seg.check2 = extractModeDefaults(seg.mode, "o2") > 0;
  if (elem["o3"].isNull()) seg.check3 = extractModeDefaults(seg.mode, "o3") > 0;
}

// True for the 4895 strobe settings, used when a sender does not post magicband.builtin.
bool isStrobeLook(const Segment &seg) {
  return seg.speed == STROBE_PERIOD && seg.intensity == STROBE_PEAK && seg.custom1 == STROBE_WIDTH;
}

}  // namespace

class MagicBandUsermod : public Usermod {
  uint8_t first_ = 255;

  static uint8_t add(void (*fn)(), const char *data) {
    // Asking for 254 skips WLED's leftover empty slots, so the ids are one block after the built-in effects.
    return strip.addEffect(254, fn, data);
  }

 public:
  void setup() override {
    CRGBPalette16 preview;
    static const uint8_t SHOW[16] = {4, 2, 22, 23, 25, 26, 18, 16, 19, 20, 21, 13, 12, 8, 5, 28};
    for (uint8_t i = 0; i < 16; i++) preview[i] = CRGB(mb::PALETTE[SHOW[i]].r, mb::PALETTE[SHOW[i]].g, mb::PALETTE[SHOW[i]].b);
    usermodPalettes.push_back({preview, PALETTE_NAME, 0, PALETTE_LABEL});

    first_ = add(&mode_mb<mb::CHASE>, D_CHASE);
    add(&mode_mb_mix, D_MIX);
    add(&mode_mb_twinkle, D_TWINKLE);
    add(&mode_mb<mb::SHIMMER>, D_SHIMMER);
    add(&mode_mb<mb::HEARTBEAT>, D_HEARTBEAT);
    add(&mode_mb<mb::PULSE>, D_PULSE);
    add(&mode_mb<mb::ALTERNATE>, D_ALTERNATE);
    add(&mode_mb_gradient, D_GRADIENT);
    add(&mode_mb_dot, D_DOT);
    add(&mode_mb_wand, D_WAND);
    add(&mode_mb_solid, D_SOLID);
  }
  void loop() override {}

  void addToConfig(JsonObject &root) override {
    JsonObject o = root.createNestedObject(F("magicband"));
    o[F("centerStart")] = centerStart;
    o[F("centerStop")] = centerStop;
  }
  bool readFromConfig(JsonObject &root) override {
    JsonObject o = root[F("magicband")];
    bool ok = !o.isNull();
    ok &= getJsonValue(o[F("centerStart")], centerStart);
    ok &= getJsonValue(o[F("centerStop")], centerStop);
    return ok;
  }

  // The ids to use in rules.
  void addToJsonInfo(JsonObject &root) override {
    JsonObject o = root.createNestedObject(F("magicband"));
    o[F("firstFx")] = first_;
    o[F("pal")] = WLED_USERMOD_PALETTE_ID_BASE - paletteSlot();
  }

  // Roles and show timing travel with the look. A segment post with no roles clears the previous look.
  void readFromJsonState(JsonObject &root) override {
    JsonObject mb = root[F("magicband")];
    const bool hasRoles = !mb.isNull() && mb[F("roles")].is<JsonArray>();
    const bool hasTiming = !mb.isNull() && (mb[F("v0")].is<int>() || mb[F("v1")].is<int>() || mb[F("plays")].is<int>()
      || mb[F("frame")].is<int>() || mb[F("fade")].is<int>() || mb[F("hold")].is<int>() || mb[F("delay")].is<int>()
      || mb[F("duration")].is<int>());
    if (hasRoles) {
      clearRoles();
      for (JsonObject item : mb[F("roles")].as<JsonArray>()) {
        const int id = item[F("id")] | -1;
        if (id < 0 || id >= MAX_NUM_SEGMENTS) continue;
        segRole[id] = parseRole(item[F("role")]);
      }
    } else if (!root[F("seg")].isNull()) clearRoles();
    if (hasTiming) readShowTiming(mb);
    else if (!root[F("seg")].isNull()) clearShow();
    // A new look that omits duration does not keep the previous duration window.
    if (!root[F("seg")].isNull() && (mb.isNull() || !mb[F("duration")].is<int>())) showDuration = 0;
    if (!mb.isNull() && mb[F("reduceAnimation")].is<bool>()) reduceAnim = mb[F("reduceAnimation")].as<bool>();
    else if (!root[F("seg")].isNull()) reduceAnim = false;
    const bool hasBuiltin = !mb.isNull() && mb[F("builtin")].is<int>();
    if (hasBuiltin) builtinLook = (uint8_t)constrain(mb[F("builtin")].as<int>(), 0, 255);
    else if (!root[F("seg")].isNull()) builtinLook = 0;
    // Only posts that carry a magicband object are treated as complete looks.
    if (!mb.isNull() && first_ != 255 && root[F("seg")].is<JsonArray>()) {
      byte index = 0;
      for (JsonObject elem : root[F("seg")].as<JsonArray>()) {
        const byte id = elem["id"] | index;                // same id rule as deserializeSegment()
        index++;
        const int fx = elem["fx"] | -1;
        if (id >= strip.getSegmentsNum() || fx < first_ || fx >= first_ + MB_LOOKS) continue;
        Segment &seg = strip.getSegment(id);
        if (!seg.isActive() || seg.mode != fx) continue;
        resetOmittedOptions(elem, seg);
        if (!hasBuiltin && hasTiming && fx == first_ + mb::HEARTBEAT && isStrobeLook(seg)) builtinLook = BUILTIN_95;
      }
    }
    // Stock WLED keeps a running effect when the same fx is posted again. A look post starts it over.
    if (!root[F("seg")].isNull() && first_ != 255) {
      for (uint8_t i = 0; i < strip.getSegmentsNum(); i++) {
        Segment &seg = strip.getSegment(i);
        if (seg.isActive() && seg.mode >= first_ && seg.mode < first_ + MB_LOOKS) seg.markForReset();
      }
    }
  }

  void addToJsonState(JsonObject &root) override {
    JsonObject o = root[F("magicband")];
    if (o.isNull()) o = root.createNestedObject(F("magicband"));
    if (showDuration) {
      o[F("duration")] = showDuration;
      o[F("fade")] = showFade;
      o[F("delay")] = showDelay;
      if (showFrameKnown) o[F("frame")] = showFrame;
    } else if (showPlays) {
      o[F("plays")] = showPlays;
      o[F("frame")] = showFrame;
      o[F("fade")] = showFade;
      o[F("hold")] = showHold;
      o[F("delay")] = showDelay;
    }
    o[F("reduceAnimation")] = reduceAnim;
    if (builtinLook) o[F("builtin")] = builtinLook;
    JsonArray roles = o.createNestedArray(F("roles"));
    for (uint8_t id = 0; id < MAX_NUM_SEGMENTS; id++) {
      if (segRole[id] == ROLE_WALK) continue;
      JsonObject item = roles.createNestedObject();
      item[F("id")] = id;
      item[F("role")] = roleName(segRole[id]);
    }
  }
};

static MagicBandUsermod magicband_usermod;
REGISTER_USERMOD(magicband_usermod);
