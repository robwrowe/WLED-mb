// MagicBand+ looks as ten small effects, plus the raw values behind them.
// Each one draws the band's five LEDs from a few packet bytes. No WLED code, no heap.
// Written from the behaviour of firmware 61, and tested against it in emulation.
#pragma once
#include <math.h>
#include <stdint.h>
#include <string.h>

namespace mb {

struct RGB { uint8_t r, g, b; };
constexpr uint8_t LEDS = 5;            // center, top right, bottom right, bottom left, top left

static const RGB PALETTE[30] = {
  {0x64,0xC8,0xFF},{0x44,0x89,0xFF},{0x10,0x50,0xFD},{0x28,0x00,0xFF},{0x00,0x00,0xFF},
  {0xB7,0x4D,0xFF},{0xD7,0x99,0xFF},{0x60,0x09,0xE3},{0xAF,0x00,0xFF},{0xF3,0x61,0xF3},
  {0xC3,0x36,0xC3},{0xC1,0x0B,0xC1},{0xFF,0x00,0xE8},{0xFF,0x00,0xC8},{0xFF,0x00,0x0A},
  {0xFF,0x82,0x05},{0xFF,0xA0,0x20},{0xFF,0x8C,0x05},{0xFF,0xFF,0x00},{0xFF,0x64,0x00},
  {0xFF,0x32,0x00},{0xFF,0x00,0x00},{0x00,0xFF,0xFF},{0x32,0xFF,0xC8},{0x00,0xC8,0x78},
  {0x00,0xFF,0x00},{0x6E,0xFF,0x00},{0xE6,0xE6,0xFF},{0xFF,0xFF,0xFF},{0x00,0x00,0x00}};

// Gradients 0x80..0xA3: stop count, then palette indexes.
static const uint8_t GRADIENTS[36][11] = {
  {7,0x15,0x14,0x12,0x19,0x17,0x04,0x08},{4,0x0A,0x05,0x06,0x0E},{3,0x04,0x02,0x14},
  {10,0x15,0x1D,0x0D,0x1D,0x04,0x1D,0x19,0x1D,0x14,0x1D},{4,0x0F,0x13,0x10,0x11},
  {7,0x15,0x14,0x12,0x19,0x16,0x04,0x0D},{3,0x15,0x1C,0x04},{3,0x19,0x1C,0x15},
  {2,0x0C,0x17},{4,0x08,0x07,0x06,0x05},{3,0x14,0x0D,0x15},{3,0x15,0x16,0x12},
  {4,0x15,0x04,0x1D,0x1D},{4,0x1C,0x16,0x1D,0x1D},{4,0x0D,0x15,0x1D,0x1D},
  {3,0x14,0x04,0x0D},{3,0x15,0x19,0x04},{3,0x0D,0x16,0x04},{3,0x0D,0x12,0x15},
  {3,0x0D,0x14,0x12},{3,0x0D,0x06,0x13},{3,0x0E,0x03,0x14},{3,0x12,0x14,0x08},
  {3,0x03,0x16,0x06},{3,0x08,0x0D,0x04},{3,0x16,0x19,0x04},{3,0x04,0x01,0x06},
  {2,0x14,0x0D},{2,0x0E,0x12},{2,0x0D,0x12},{2,0x14,0x04},{2,0x15,0x0D},{2,0x04,0x16},
  {2,0x08,0x15},{2,0x0D,0x03},{2,0x17,0x08}};

enum Kind : uint8_t { CHASE, COLOR_MIX, TWINKLE, SHIMMER, HEARTBEAT, PULSE, ALTERNATE, GRADIENT, DOT, KINDS };

struct Params {
  uint8_t sx, ix, c1, c2, c3;
  uint8_t fr;                          // band frame code: 0=50 ms, 1=100, 2=250, 3=500
  bool o1, o2, o3;
  RGB led[LEDS];                       // one colour per LED
  uint8_t stops;                       // how many of them were given (gradient stops)
};

// Everything a running effect must remember between frames. All zero is a fresh start.
struct State {
  uint32_t base, frameAt, spinAt;
  uint64_t rng;
  float walk, spark[LEDS];
  uint8_t sparkWait[LEDS], order[LEDS], step;
  uint64_t loopSeed;                   // random sequence repeats with the 30-frame loop
  uint32_t waveLoop;
  RGB from[LEDS], to[LEDS], held[LEDS];
  bool started, drawn;                 // drawn: this band frame has already been evaluated
};

// One twinkle pixel on a long strip. Times are in band frames and run between frames.
struct StripSpark { float age, fade, cycle; };

// Average timing of sparkleSlot() for the current chance and decay, in band frames.
struct SparkTiming { float fade, rest, rise; };

class Fx {
  const Params &p_;
  State &s_;
  uint32_t now_;
  Kind kind_ = CHASE;                  // set by draw(), so a wave can tell which look is running
  uint8_t r_[0x68] = {0};              // the band's registers, rebuilt on every call (a packet byte can name one)
  uint8_t depth_ = 0;

  uint32_t rnd(uint32_t n) {
    s_.rng = s_.rng * 0x5851F42D4C957F2DULL + 1;
    return ((uint32_t)(s_.rng >> 32) & 0x7FFFFFFF) % n;
  }
  float unit() { return rnd(4096) / 4096.0f; }            // random value in [0, 1)
  static float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
  static float sine(float turns) { return sinf(turns * 6.2831853f); }
  static RGB mix(RGB a, RGB b, float t) {
    t = clamp01(t);
    return {(uint8_t)(a.r + (b.r - a.r) * t), (uint8_t)(a.g + (b.g - a.g) * t), (uint8_t)(a.b + (b.b - a.b) * t)};
  }
  static uint8_t scaleChan(uint8_t c, uint8_t s) {
    const uint8_t v = (uint8_t)((uint16_t)c * s / 255);
    return v < c ? v : c;                                 // never write above the source colour
  }
  static RGB scale(RGB c, uint8_t s) {
    return {scaleChan(c.r, s), scaleChan(c.g, s), scaleChan(c.b, s)};
  }

  // A packet byte below 0x80 means twice its value. From 0x80 up it names a live source.
  uint8_t val(uint8_t b) { return b & 0x80 ? get(b & 0x7F) : (uint8_t)(b << 1); }
  // Chase brightness stays a ceiling: 0-127 dim, FC is full, other live sources do not ramp.
  uint8_t chaseLevel(uint8_t b) {
    if (!(b & 0x80)) return (uint8_t)(b << 1);
    if (b == 0xFC) return 255;
    if (b == 0xFB) return 1;
    return 255;
  }
  uint8_t atLeast1(uint8_t v) { return v ? v : 1; }

  uint8_t get(uint8_t r) {
    if (depth_ > 6) return 0;
    depth_++;
    uint8_t v = 0;
    if (r == 0) v = (uint8_t)((now_ - s_.base) / 100);
    else if (r <= 0x30) v = r_[r];
    else if (r <= 0x66) v = val(r_[r]);
    else switch (r) {
      case 0x6C: v = r_[0x24 + (uint64_t)((now_ - s_.base) % periodMs(val(r_[0x53]), false)) * 4 / periodMs(val(r_[0x53]), false)]; break;
      case 0x70: v = wave(0x3D, 0); break;
      case 0x72: v = wave(0x41, r_[0x45]); break;
      case 0x74: v = wave(0x46, r_[0x4A]); break;
      case 0x76: v = rnd(256); break;
      case 0x77: case 0x7D: v = window(r == 0x7D); break;
      case 0x7A: v = 255 - val(r_[0x4C]); break;
      case 0x7B: v = 1; break;
      case 0x7C: v = 255; break;
    }
    depth_--;
    return v;
  }

  uint32_t periodMs(uint8_t period, bool fast) {
    return atLeast1(period) * (fast ? 1u : 100u);
  }

  // The band plays one pre-rendered 30-frame loop, so a random wave repeats that loop.
  void syncLoop() {
    prepare();
    const uint32_t loop = (now_ - s_.base) / loopMs();
    if (loop == s_.waveLoop) return;
    s_.rng = s_.loopSeed;
    s_.waveLoop = loop;
    s_.walk = 0.5f;
  }

  // Waveform registers: mode, period, low, high. Mode bits: 0-3 shape, 4 skew, 5 fast, 6 reverse, 7 once.
  uint8_t wave(uint8_t at, uint8_t phase) {
    const uint8_t mode = r_[at], period = val(r_[at + 1]);
    // The band renders 30 frames, then plays that loop again. The wave restarts with that loop,
    // so a cycle that has not finished cuts back to its start.
    const uint32_t elapsed = (now_ - s_.base) % loopMs();
    uint32_t span = periodMs(period, mode & 0x20);
    // This Color Mix period byte lands on 800 ms. The bench cycle is about 150 ms longer.
    if (kind_ == COLOR_MIX && !(mode & 0x20) && span == 800) span += 150;
    float t = (float)elapsed / (float)span + val(phase) / 255.0f;
    if (!period) t = val(phase) / 255.0f;
    const uint8_t cycle = (uint32_t)t;
    if (mode & 0x80) t = t > 1 ? 1 : t;
    else t -= floorf(t);
    if (mode & 0x10) {
      const float d = (val(r_[0x4B]) + 1) / 257.0f;
      t = t > d ? (t - d) / (1 - d) * 0.5f + 0.5f : t / (d + d);
    }
    if (mode & 0x40) t = 1 - t;
    float w = 0;
    switch (mode & 0x0F) {
      case 2: w = sine(t) * 0.5f + 0.5f; break;
      case 4: w = sine(t * 0.5f); break;
      case 5: w = sine(t + 0.25f) * 0.5f + 0.5f; break;
      case 6: w = t; break;
      case 7: w = t < 0.5f ? 1 : 0; break;
      case 9: w = (t < 0.5f ? t : 1 - t) * 2; break;
      case 10: {                                          // smooth noise, same every run
        const float a = noise(cycle), b = noise(cycle + 1);
        w = a + (b - a) * t; break;
      }
      case 11: {                                          // wandering brightness
        const float by = (255 - r_[at + 1]) / 255.0f * 0.05f;
        w = s_.walk = clamp01(s_.walk + (rnd(100) > 69 ? by : -by)); break;
      }
    }
    const int lo = val(r_[at + 2]), hi = val(r_[at + 3]);
    const float v = lo + (hi - lo) * clamp01(w);
    return v > 0 ? (uint8_t)v : 0;
  }
  static float noise(uint8_t i) {
    const uint64_t x = i * 0x5851F42D4C957F2DULL + 1;
    return ((uint32_t)(x >> 32) & 0x7FFFFFFF) % 1000 / 1000.0f;
  }

  // High while register 32 is within `width` of register 34.
  uint8_t window(bool soft) {
    const int width = atLeast1(val(r_[0x35]));
    int d = (int)val(r_[0x32]) - (int)val(r_[0x34]);
    if (d < 0) d = -d;
    float x = d <= width ? (float)(width - d) / width : 0;
    if (soft) x = sine(x * 0.25f);
    return (uint8_t)(clamp01(x) * 255);
  }

  RGB gradient(uint8_t id, uint8_t pos, bool smooth) {
    const bool own = !(id & 0x80) || id > 0xA3;           // not built in: use the segment's colours
    const uint8_t *g = GRADIENTS[own ? 0 : id & 0x7F];
    const uint8_t n = own ? p_.stops : g[0];
    auto stop = [&](uint8_t i) { return own ? p_.led[i] : PALETTE[g[1 + i]]; };
    const uint8_t i = (n * pos) >> 8;
    return smooth ? mix(stop(i), stop((i + 1) % n), n * pos / 256.0f - i) : stop(i);
  }

  RGB sparkleSlot(float &v, uint8_t &wait, RGB color) {   // flash at random, then decay
    if (v < 0.05f && !wait) {
      if (rnd(128) < atLeast1(val(p_.sx))) { wait = 255; v = 1; }
    } else if (wait && wait < 255) wait--;             // 255 = still fading
    const float show = v > 0.05f ? v : 0;
    if (show > 0) {
      v = show * (atLeast1(val(p_.ix)) / 255.0f + 1) * 0.5f;
      if (v < 0.05f) wait = 5;
    }
    return mix({0, 0, 0}, color, show);
  }

  RGB candleSlot(float &v, uint8_t &wait) {               // drift between the first two colours
    const uint8_t level = atLeast1(val(p_.sx));
    const float rate = (255 - atLeast1(val(p_.ix))) / 255.0f * 0.1f;
    const bool down = rnd(255) < level;
    if (!wait) { v = ((int)level + (int)rnd(50) - 25) / 255.0f; wait = 1; }
    v = clamp01(v * (1 + (down ? -rate : rate)));
    return mix(p_.led[1], p_.led[0], v);
  }

  RGB sparkle(uint8_t i) { return sparkleSlot(s_.spark[i], s_.sparkWait[i], p_.led[i]); }
  RGB candle(uint8_t i) { return candleSlot(s_.spark[i], s_.sparkWait[i]); }

  static uint16_t frameMs(uint8_t code) {                 // top two bits of the show's v1 byte
    static const uint16_t MS[4] = {50, 100, 250, 500};
    return MS[code & 3];
  }
  uint32_t loopMs() const { return 30u * frameMs(p_.fr); } // length of the rendered 30-frame loop

  // Move every colour one place per step. The band only moves on a frame, so steps round up to one.
  void spin(RGB *out, uint8_t stepByte, uint8_t frameCode, bool shuffle) {
    // WLED speed 128 is not a chase step. The packet fallback is 32, and 128 would read the clock.
    const uint8_t step = (stepByte & 0x80) ? 32 : stepByte;
    const uint8_t v = val(step);
    const uint32_t f = frameMs(frameCode), stepMs = ((v > 0x40 ? 2u * v : 128u) / f + 1) * f;
    if (now_ - s_.spinAt >= stepMs) {
      s_.spinAt += (now_ - s_.spinAt) / stepMs * stepMs;
      if (shuffle) for (uint8_t &o : s_.order) o = rnd(LEDS);
      else s_.step = (s_.step + 1) % LEDS;
    }
    RGB from[LEDS];
    memcpy(from, out, sizeof from);
    for (uint8_t i = 0; i < LEDS; i++) out[i] = from[shuffle ? s_.order[i] : (i + s_.step) % LEDS];
  }

  uint8_t mode() const { return (p_.c3 & 0x1F) | (p_.o1 ? 0x80 : 0) | (p_.o2 ? 0x40 : 0) | (p_.o3 ? 0x20 : 0); }

  // One LED frame, before any smoothing.
  void frame(Kind kind, RGB *out) {
    r_[0x40] = r_[0x44] = r_[0x49] = 0x7F;                // waves reach full by default
    r_[0x4B] = 0x40; r_[0x0A] = 0x10;
    for (uint8_t i = 0; i < LEDS; i++) r_[0x15 + i] = i;
    uint8_t level = 255;
    switch (kind) {
      case CHASE: level = chaseLevel(p_.ix); break;
      case HEARTBEAT:
        r_[0x3D] = p_.c3; r_[0x3E] = p_.sx;
        r_[0x32] = 0xF0; r_[0x34] = p_.ix; r_[0x35] = p_.c1;
        level = window(p_.o1);
        break;
      case PULSE:
        r_[0x41] = mode(); r_[0x42] = p_.sx; r_[0x43] = p_.ix; r_[0x45] = p_.c2; r_[0x4B] = p_.c1;
        level = get(0x72);
        break;
      case COLOR_MIX: case ALTERNATE:
        r_[0x46] = mode() & 0x7F; r_[0x47] = p_.sx;
        r_[0x48] = kind == ALTERNATE ? p_.ix : 0;
        r_[0x4A] = 0x40;
        break;
      case GRADIENT:
        r_[0x46] = p_.c3 | (p_.o3 ? 0x40 : 0); r_[0x47] = p_.sx; r_[0x4A] = 0x40;
        break;
      case SHIMMER:
        r_[0x53] = p_.sx; r_[0x24] = r_[0x26] = p_.ix; r_[0x25] = r_[0x27] = p_.c1;
        break;
      default: break;
    }
    const uint8_t w = kind == COLOR_MIX || kind == ALTERNATE || kind == GRADIENT ? get(0x74) : 0;
    const uint8_t lit = kind == SHIMMER ? get(0x6C) >> 1 : 0x1F;

    for (uint8_t i = 0; i < LEDS; i++) {
      RGB c = p_.led[i];
      switch (kind) {
        case COLOR_MIX: {
          // Spread up to 5 is the centre/ring cross-fade. A larger spread offsets each LED and walks.
          const uint8_t spread = isRing(COLOR_MIX, p_) ? 0 : val(p_.ix);
          uint8_t m = w + spread * i;
          if (i) m = ~m;
          c = mix(p_.led[0], p_.led[1], m / 255.0f); break;
        }
        case ALTERNATE: c = scale(c, i ? 255 - w : w); break;
        case TWINKLE: c = p_.o2 ? candle(i) : sparkle(i); break;
        case GRADIENT: c = gradient(p_.c1, w + val(p_.ix) * i, p_.o2); break;
        case DOT: {
          const uint8_t k = atLeast1(val(p_.sx));
          const uint8_t at = (uint8_t)((now_ - s_.base) % (100u * k) / 100u);
          c = p_.led[at == (uint8_t)((val(p_.ix) >> 4) * i) % k ? 0 : 1]; break;
        }
        default: break;
      }
      out[i] = lit >> i & 1 ? c : RGB{0, 0, 0};
    }
    if (kind == CHASE) spin(out, p_.sx, p_.fr, p_.o1);
    if (kind == COLOR_MIX && p_.o1) spin(out, p_.c1, p_.fr, false);
    if (kind == GRADIENT && p_.o1) spin(out, 0x20, p_.fr, false);
    if (level < 255) for (uint8_t i = 0; i < LEDS; i++) out[i] = scale(out[i], level);
  }

 public:
  Fx(const Params &p, State &s, uint32_t now) : p_(p), s_(s), now_(now) {}

  // Two kinds of two-color show. True: the center plays against the ring, whose four LEDs move together.
  // False: each LED is its own step. A Color Mix offset of up to 5 (about 4% of a wave per LED) still reads as a ring.
  static constexpr uint8_t RING_SPREAD = 5;
  static bool isRing(Kind kind, const Params &p) {
    if (kind == COLOR_MIX) { if (p.o1 || p.ix > RING_SPREAD) return false; }
    else if (kind != HEARTBEAT && kind != PULSE && kind != ALTERNATE) return false;
    for (uint8_t i = 2; i < LEDS; i++) if (memcmp(&p.led[i], &p.led[1], sizeof(RGB))) return false;
    return true;
  }

  // A Color Mix that moves the center/ring pair around the five LEDs is a chase, so its pixels keep their order.
  static bool isMixChase(const Params &p) { return p.o1 && p.ix <= RING_SPREAD; }

  void prepare() {
    if (s_.started) return;
    s_.started = true;
    s_.base = s_.frameAt = s_.spinAt = now_;
    s_.loopSeed = s_.rng;
    s_.walk = 0.5f;
    for (uint8_t i = 0; i < LEDS; i++) s_.order[i] = i;
  }

  // Twinkles advance once per band frame, so their rate depends on the frame time.
  // `repeatLoop` false lets the random sequence run on past the 30-frame loop.
  uint8_t twinkleFrames(uint16_t &ms, bool repeatLoop = true) {
    if (repeatLoop) syncLoop();
    else prepare();
    ms = frameMs(p_.fr);
    uint32_t due = (now_ - s_.frameAt) / ms;
    s_.frameAt += due * ms;
    if (due > 8) due = 8;
    return (uint8_t)due;
  }

  float twinkleBlend(uint16_t ms) const {
    return (float)(now_ - s_.frameAt) / ms;
  }

  RGB stepTwinkle(float &spark, uint8_t &wait, RGB color) {
    return p_.o2 ? candleSlot(spark, wait) : sparkleSlot(spark, wait, color);
  }

  // Measure the band twinkle so a long strip flashes at the same average rate and brightness.
  SparkTiming sparkTiming() {
    const uint8_t chance = atLeast1(val(p_.sx));
    const float odds = chance < 128 ? chance / 128.0f : 1.0f;
    const float keep = (atLeast1(val(p_.ix)) / 255.0f + 1) * 0.5f;
    float lit = ceilf(logf(0.05f) / logf(keep));          // frames until the spark drops below 0.05
    if (lit < 1) lit = 1;
    const float energy = (1 - powf(keep, lit)) / (1 - keep);
    const float cycle = lit + 4 + 1 / odds;               // lit frames, the 5-frame wait, then the random wait
    float rise = 60.0f / frameMs(p_.fr);                  // short rise, so a flash does not pop on
    if (rise > 0.5f) rise = 0.5f;
    // The strip decay below has an area of 1/3 of its length, the rise 1/2. Size it to carry the same light.
    float fade = rise + (energy - rise * 0.5f) * 3;
    if (fade > cycle - 1) fade = cycle - 1;
    return {fade, cycle - fade, rise};
  }

  // Pick this flash's own fade and rest. Both average out to the band timing.
  void nextSpark(StripSpark &spark, const SparkTiming &timing) {
    spark.fade = timing.fade * (0.7f + 0.6f * unit());
    spark.cycle = spark.fade + timing.rest * (0.25f + 1.5f * unit());
  }

  // Start a pixel at a random point of its cycle, so the strip does not open with one shared burst.
  void primeSpark(StripSpark &spark, const SparkTiming &timing) {
    nextSpark(spark, timing);
    spark.age = unit() * spark.cycle;
  }

  // Advance one strip pixel by `frames` band frames and return its colour.
  RGB stepSpark(StripSpark &spark, const SparkTiming &timing, float frames, RGB color) {
    spark.age += frames;
    if (spark.age >= spark.cycle) {
      spark.age -= spark.cycle;
      nextSpark(spark, timing);
      if (spark.age >= spark.cycle) spark.age = unit() * spark.cycle; // after a long stall
    }
    if (spark.age >= spark.fade) return {0, 0, 0};
    if (spark.age < timing.rise) return mix({0, 0, 0}, color, spark.age / timing.rise);
    const float left = (spark.fade - spark.age) / (spark.fade - timing.rise);
    return mix({0, 0, 0}, color, left * left);
  }

  // Band frames elapsed since the last call, for twinkles that run between frames.
  float sparkElapsed() {
    prepare();
    const uint32_t elapsed = now_ - s_.frameAt;
    s_.frameAt = now_;
    return (float)elapsed / frameMs(p_.fr);
  }

  static RGB blend(RGB a, RGB b, float t) { return mix(a, b, t); }

  uint32_t heldAt() const { return s_.frameAt; }

  // Time a smoothed fade travels toward from the held frame. The last frame of a loop stops just
  // short of the restart, so a finished fade does not ramp back up before the loop cuts or ends.
  uint32_t fadeTarget() const {
    const uint32_t next = s_.frameAt + frameMs(p_.fr);
    return (next - s_.base) % loopMs() ? next : next - 1;
  }
  uint8_t spinStep() const { return s_.step; }

  // Dot for one band LED at time `at`. `phase` offsets the 100 ms step so each pixel can flash alone.
  RGB dotAt(uint32_t at, uint8_t ledIndex, uint8_t phase) {
    const State saved = s_;
    const uint32_t savedNow = now_;
    kind_ = DOT;
    prepare();
    now_ = at;
    const uint8_t k = atLeast1(val(p_.sx));
    const uint8_t step = (uint8_t)(((now_ - s_.base) / 100u + phase) % k);
    const uint8_t slot = (uint8_t)(((val(p_.ix) >> 4) * ledIndex) % k);
    const RGB c = p_.led[step == slot ? 0 : 1];
    s_ = saved;
    now_ = savedNow;
    return c;
  }

  // Gradient for one band LED at time `at`. `phase` offsets the wave. `seed` isolates a random period.
  RGB gradientAt(uint32_t at, uint8_t ledIndex, uint8_t phase, uint64_t seed) {
    const State saved = s_;
    const uint32_t savedNow = now_;
    kind_ = GRADIENT;
    prepare();
    now_ = at;
    syncLoop();
    if (seed) s_.rng = seed;
    r_[0x40] = r_[0x44] = r_[0x49] = 0x7F;
    r_[0x4B] = 0x40; r_[0x0A] = 0x10;
    for (uint8_t i = 0; i < LEDS; i++) r_[0x15 + i] = i;
    r_[0x46] = p_.c3 | (p_.o3 ? 0x40 : 0); r_[0x47] = p_.sx; r_[0x4A] = phase;
    const uint8_t w = get(0x74);
    const RGB c = gradient(p_.c1, w + val(p_.ix) * ledIndex, p_.o2);
    s_ = saved;
    now_ = savedNow;
    return c;
  }

  // Color Mix for one band LED at time `at`. `phase` offsets the wave. `seed` isolates a random period.
  RGB colorMixAt(uint32_t at, uint8_t ledIndex, uint8_t phase, uint64_t seed) {
    const State saved = s_;
    const uint32_t savedNow = now_;
    kind_ = COLOR_MIX;
    prepare();
    now_ = at;
    syncLoop();
    if (seed) s_.rng = seed;
    r_[0x40] = r_[0x44] = r_[0x49] = 0x7F;
    r_[0x4B] = 0x40; r_[0x0A] = 0x10;
    for (uint8_t i = 0; i < LEDS; i++) r_[0x15 + i] = i;
    r_[0x46] = mode() & 0x7F; r_[0x47] = p_.sx; r_[0x48] = 0; r_[0x4A] = phase;
    const uint8_t w = get(0x74);
    const uint8_t spread = val(p_.ix);
    uint8_t m = w + spread * ledIndex;
    if (ledIndex) m = ~m;
    const RGB c = mix(p_.led[0], p_.led[1], m / 255.0f);
    s_ = saved;
    now_ = savedNow;
    return c;
  }

  // Square, noise, and chase stay on the band frame. A sine or ramp can move between frames.
  bool smoothFade(Kind kind) const {
    if (kind == PULSE || kind == HEARTBEAT || kind == GRADIENT) return true;
    if (kind != COLOR_MIX && kind != ALTERNATE) return false;
    const uint8_t shape = p_.c3 & 0x0F;
    return shape == 2 || shape == 4 || shape == 5 || shape == 6 || shape == 9;
  }

  void draw(Kind kind, RGB *out) {
    kind_ = kind;
    const bool fresh = !s_.started;
    prepare();
    // Hold each band frame, the way the rendered 30-frame loop is played back.
    const uint16_t holdMs = frameMs(p_.fr);
    const uint32_t wall = now_;
    if (kind != TWINKLE) {
      // Evaluate each band frame once. A live source such as a random period must not
      // be read again on the WLED frames that only hold that band frame.
      if (!s_.drawn) {
        now_ = s_.base;
        syncLoop();
        frame(kind, s_.held);
        s_.frameAt = s_.base;
        s_.drawn = true;
      }
      uint32_t due = wall > s_.frameAt ? (wall - s_.frameAt) / holdMs : 0;
      if (due > 60) {                                    // long stall: skip ahead, then render the recent frames
        s_.frameAt += (due - 60) * holdMs;
        due = 60;
      }
      while (due--) {
        s_.frameAt += holdMs;
        now_ = s_.frameAt;
        syncLoop();
        frame(kind, s_.held);
      }
      memcpy(out, s_.held, sizeof s_.held);
      // The band holds each rendered frame. A fade can still travel between those frames.
      if (smoothFade(kind) && wall > s_.frameAt) {
        const float t = (float)(wall - s_.frameAt) / (float)holdMs;
        if (t > 0 && t < 1) {
          const State saved = s_;
          RGB next[LEDS];
          now_ = fadeTarget();
          syncLoop();
          frame(kind, next);
          s_ = saved;
          for (uint8_t i = 0; i < LEDS; i++) out[i] = mix(s_.held[i], next[i], t);
        }
      }
      return;
    }

    now_ = s_.base + (wall - s_.base) / holdMs * holdMs;   // advance the decay on the band frame
    syncLoop();
    if (fresh) { frame(kind, s_.from); memcpy(s_.to, s_.from, sizeof s_.to); }

    uint16_t ms = 0;
    uint8_t due = twinkleFrames(ms);
    while (due--) { memcpy(s_.from, s_.to, sizeof s_.from); frame(kind, s_.to); }
    now_ = wall;                                           // then fade between those frames
    const float t = twinkleBlend(ms);
    for (uint8_t i = 0; i < LEDS; i++)
      out[i] = mix(s_.from[i], s_.to[i], t);
  }
};

}  // namespace mb
