// WLED usermod: MagicBand+ looks as separate effects, and a "magicband" palette.
//
// The band has five LEDs: center, top right, bottom right, bottom left, top left.
// Stepped shows, where each LED does its own thing, repeat all five along the segment.
// Twinkle, Candle, and Wand give every pixel its own clock. Pixel i still takes the
// colour of band LED i % 5, so a five-colour strobe keeps those colours.
// Ring shows, where the center plays against the ring, put the center on the pixels set as
// "center" in the usermod settings and the ring on the rest. The effect picks from its own values.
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

struct Data { mb::State state; uint8_t roll[mb::LEDS]; uint16_t twinkleCount; };
struct PixelTwinkle { float spark; uint8_t wait; mb::RGB from, to; };

uint32_t toColor(mb::RGB c) { return RGBW32(c.r, c.g, c.b, 0); }
mb::RGB toRGB(uint32_t c) { return {R(c), G(c), B(c)}; }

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
    d->state.rng = hw_random();
    for (uint8_t &r : d->roll) r = hw_random8(28);
  }
  p.sx = SEGMENT.speed;   p.ix = SEGMENT.intensity;
  p.c1 = SEGMENT.custom1; p.c2 = SEGMENT.custom2; p.c3 = SEGMENT.custom3;
  p.o1 = SEGMENT.check1;  p.o2 = SEGMENT.check2;  p.o3 = SEGMENT.check3;
  readColors(p, d->roll);
  return d;
}

// Paint one band frame onto the segment: repeat five LEDs, or split center and ring.
void paintBand(const mb::RGB *led, bool ring) {
  for (unsigned i = 0; i < SEGLEN; i++) {
    unsigned n = i % mb::LEDS;
    if (ring) {
      const unsigned at = SEGMENT.start + i * SEGMENT.groupLength();
      n = at >= centerStart && at < centerStop ? 0 : 1 + i % (mb::LEDS - 1);
    }
    SEGMENT.setPixelColor(i, toColor(led[n]));
  }
}

template <mb::Kind KIND> void mode_mb() {
  mb::Params p;
  Data *d = begin(p);
  if (!d) { SEGMENT.fill(SEGCOLOR(0)); return; }
  mb::RGB led[mb::LEDS];
  mb::Fx(p, d->state, strip.now).draw(KIND, led);
  paintBand(led, centerStop > centerStart && mb::Fx::isRing(KIND, p));
}

// Fill params the same way begin() does, after the caller has allocated and seeded Data.
void fillParams(mb::Params &p, Data *d) {
  p.sx = SEGMENT.speed;   p.ix = SEGMENT.intensity;
  p.c1 = SEGMENT.custom1; p.c2 = SEGMENT.custom2; p.c3 = SEGMENT.custom3;
  p.o1 = SEGMENT.check1;  p.o2 = SEGMENT.check2;  p.o3 = SEGMENT.check3;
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
  const bool reset = SEGENV.call == 0 || d->twinkleCount != SEGLEN;
  if (reset) {
    memset(SEGENV.data, 0, need);
    d->state.rng = hw_random();
    for (uint8_t &r : d->roll) r = hw_random8(28);
    d->twinkleCount = SEGLEN;
  }
  mb::Params p;
  fillParams(p, d);
  mb::Fx fx(p, d->state, strip.now);
  uint16_t ms = 0;
  uint8_t due = fx.twinkleFrames(ms);
  if (reset) {
    for (unsigned i = 0; i < SEGLEN; i++) {
      pix[i].to = fx.stepTwinkle(pix[i].spark, pix[i].wait, p.led[i % mb::LEDS]);
      pix[i].from = pix[i].to;
    }
  }
  while (due--) {
    for (unsigned i = 0; i < SEGLEN; i++) {
      pix[i].from = pix[i].to;
      pix[i].to = fx.stepTwinkle(pix[i].spark, pix[i].wait, p.led[i % mb::LEDS]);
    }
  }
  const float t = fx.twinkleBlend(ms);
  for (unsigned i = 0; i < SEGLEN; i++) {
    const mb::RGB c = p.o1 ? mb::Fx::blend(pix[i].from, pix[i].to, t) : pix[i].to;
    SEGMENT.setPixelColor(i, toColor(c));
  }
}

uint32_t hash32(uint32_t x) {
  x ^= x >> 16; x *= 0x45D9F3Bu; x ^= x >> 16; x *= 0x45D9F3Bu; return x ^ (x >> 16);
}

// CD07 wand strobe: every pixel flashes on its own clock. The character is a guess, to tune beside a wand.
void mode_mb_wand() {
  mb::Params p;
  if (!begin(p)) { SEGMENT.fill(SEGCOLOR(0)); return; }
  const uint32_t base = 1600 - p.sx * 6, tail = 20 + p.ix * 4;
  for (unsigned i = 0; i < SEGLEN; i++) {
    const uint32_t seed = hash32(i + 1), slot = base * (180 + (seed & 0x7F)) / 256 + 1;
    const uint32_t at = strip.now + (seed >> 8) % slot, r = hash32(seed + at / slot), in = at % slot;
    const uint32_t start = (r >> 8) % (slot / 2 + 1);
    uint32_t level = p.c1;
    if ((r & 0xFF) <= p.c2 && in >= start && in - start < tail) level = max<uint32_t>(level, 255 - (in - start) * 255 / tail);
    if (level > 255) level = 255;
    SEGMENT.setPixelColor(i, color_blend(BLACK, toColor(p.led[i % mb::LEDS]), level));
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
    add(&mode_mb<mb::COLOR_MIX>, D_MIX);
    add(&mode_mb_twinkle, D_TWINKLE);
    add(&mode_mb<mb::SHIMMER>, D_SHIMMER);
    add(&mode_mb<mb::HEARTBEAT>, D_HEARTBEAT);
    add(&mode_mb<mb::PULSE>, D_PULSE);
    add(&mode_mb<mb::ALTERNATE>, D_ALTERNATE);
    add(&mode_mb<mb::GRADIENT>, D_GRADIENT);
    add(&mode_mb<mb::DOT>, D_DOT);
    add(&mode_mb_wand, D_WAND);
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
};

static MagicBandUsermod magicband_usermod;
REGISTER_USERMOD(magicband_usermod);
