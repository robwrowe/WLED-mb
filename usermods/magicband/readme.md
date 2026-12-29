# MagicBand effects

This WLED 16.1.0 build adds eleven MagicBand looks and a `magicband` palette. Stock WLED does not have them. Effect ids move when the built-in effect list changes, so read the ids from the controller before posting a look.

MagicBand looks compensate for WLED color gamma so low levels stay visible and dim fades keep their steps.

The band has five LEDs, in this order: center, top right, bottom right, bottom left, top left.

## Find the ids

```text
GET /json/info
```

```json
"magicband": { "firstFx": 223, "pal": 255 }
```

Use those two numbers. On this build they are typically 223 and 255. Another usermod palette can move the palette id.

| Offset | Look | `fx` when `firstFx` is 223 |
|-------:|------|---------------------------:|
| 0 | MB Chase | 223 |
| 1 | MB Color Mix | 224 |
| 2 | MB Twinkle | 225 |
| 3 | MB Shimmer | 226 |
| 4 | MB Heartbeat | 227 |
| 5 | MB Pulse | 228 |
| 6 | MB Alternate | 229 |
| 7 | MB Gradient | 230 |
| 8 | MB Dot | 231 |
| 9 | MB Wand | 232 |
| 10 | MB Solid | 233 |

`fx` = `firstFx` + offset.

Stock WLED Solid reads `col` as RGB. Palette-number posts must use MB Solid, not effect 0.

## Colors

Set the segment palette to `magicband.pal`. The color slots then hold palette numbers, not RGB.

```json
"col": [[21, 21, 255], [255, 255, 255], [255, 255, 255]]
```

The five numbers are read from color 1 and color 2: `col[0][0]`, `col[0][1]`, `col[0][2]`, `col[1][0]`, `col[1][1]`.

| Number | Meaning |
|-------:|---------|
| 0-29 | Palette color |
| 31 | Random color, picked when the look starts |
| 32-255 | Not given. That LED repeats the previous one |

One number colors every LED. Two numbers set center and ring: the first is the center, the second fills the other four.

Post `"transition": 0`. A transition blends the palette numbers and does not blend the colors.

Any other palette uses ordinary WLED colors. Color 1 is the center and color 2 is the ring. Palette 2 (`* Color 1`) puts color 1 on every LED, so an RGB solid can run on MB Solid and keep dim values that WLED gamma would round to black. Palettes above 5 give five evenly spaced samples of that palette.

### Palette

| # | RGB | Name | # | RGB | Name |
|--:|-----|------|--:|-----|------|
| 0 | `64C8FF` | sky blue | 15 | `FF8205` | amber |
| 1 | `4489FF` | cornflower blue | 16 | `FFA020` | light orange |
| 2 | `1050FD` | royal blue | 17 | `FF8C05` | amber |
| 3 | `2800FF` | indigo | 18 | `FFFF00` | yellow |
| 4 | `0000FF` | blue | 19 | `FF6400` | dark orange |
| 5 | `B74DFF` | lavender | 20 | `FF3200` | orange |
| 6 | `D799FF` | light lavender | 21 | `FF0000` | red |
| 7 | `6009E3` | violet | 22 | `00FFFF` | cyan |
| 8 | `AF00FF` | purple | 23 | `32FFC8` | mint |
| 9 | `F361F3` | light pink-purple | 24 | `00C878` | teal green |
| 10 | `C336C3` | orchid | 25 | `00FF00` | green |
| 11 | `C10BC1` | magenta | 26 | `6EFF00` | lime |
| 12 | `FF00E8` | hot pink | 27 | `E6E6FF` | cool white |
| 13 | `FF00C8` | pink | 28 | `FFFFFF` | white |
| 14 | `FF000A` | crimson | 29 | `000000` | off |

## Sliders

The WLED effect controls are the look's parameters. A packet byte can be copied straight into the matching control.

A value from 0 to 127 means twice that value inside the effect. A value from 128 to 255 names a live source. Chase brightness is the exception: 0-127 dim, `252` (`FC`) is full, and other values 128 and up stay at full. Chase speed 128 is not a step time. The effect uses the default step, 32.

| Look | Speed `sx` | Intensity `ix` | Custom 1 | Custom 2 | Custom 3 | Options |
|------|------------|----------------|----------|----------|----------|---------|
| Chase | step time | brightness | | | band frame | Shuffle |
| Color Mix | period | offset per LED | step time | band frame | wave | Move, Reverse, Fast |
| Twinkle | chance | decay | | | band frame | Smooth, Candle |
| Shimmer | period | LEDs A | LEDs B | | | |
| Heartbeat | period | peak | width | | wave | Soft |
| Pulse | period | low level | skew | phase | wave | Once, Reverse, Fast |
| Alternate | period | low level | | | wave | Reverse, Fast |
| Gradient | period | offset per LED | gradient | band frame | wave | Move, Smooth, Reverse |
| Dot | steps | spacing | | | | |
| Wand | rate | tail | glow | density | |
| Solid | | | | | | |

Color Mix offset 0-5 keeps the four ring LEDs together, so the center and the ring trade colors and the ring stays put. A larger offset steps the blend from one LED to the next. Move also walks the colors. The blend follows the packet wave. Mode 2 is a sine cross-fade.

On a strip longer than five pixels, a stepped Color Mix gives every pixel its own mix clock, like Twinkle and Wand. Pixel i still follows band LED i % 5, unless a segment role binds that pixel to one LED. A center/ring Color Mix stays grouped. Move with an offset of 0-5 is a chase: the five band LEDs repeat in order along the segment, on `outer` and `inner` roles too, so the odd color travels from pixel to pixel. A five-pixel strip still paints the five band LEDs.

On a strip longer than five pixels, Dot gives every pixel its own flash clock the same way. Pixel i still follows band LED i % 5, unless a segment role binds that pixel to one LED. A five-pixel strip still paints the five band LEDs.

On a strip longer than five pixels, Gradient with an offset above 0 gives every pixel its own gradient clock the same way. Pixel i still follows band LED i % 5, unless a segment role binds that pixel to one LED. Gradient offset 0 is a color loop: every pixel shows the same color while the hue shifts, with Move on or off. A five-pixel strip still paints the five band LEDs.

On a strip longer than five pixels, Twinkle starts each pixel at a random point in its cycle and varies the fade and the pause of every flash. The average flash rate and brightness match the band, and the strip does not pulse in waves. Each segment draws its own random sequence, including segments bound to a role, and that sequence does not restart with the 30-frame loop. Candle on a long strip also keeps its own running sequence per segment. A five-pixel strip still twinkles like the band.

Stepped Color Mix, Dot, Gradient, and Wand derive each pixel's clock from both the segment and the pixel's place in it, so several segments running the same look do not copy each other.

Band frame is 0 = 50 ms, 1 = 100 ms, 2 = 250 ms, 3 = 500 ms. Chase, shimmer, and a square wave hold each band frame. A sine, triangle, or ramp fade keeps moving between those frames. Twinkle decay does the same, and on a long strip each Twinkle flash also starts between frames.

Wave uses the low 5 bits as the shape. Once, Reverse, and Fast are the option bits for Pulse, Color Mix, Alternate, and Gradient.

`magicband.reduceAnimation` true keeps the same effect and colors, and lowers twinkle chance. Chase is unchanged.

`magicband.builtin` 149 (`0x95`) draws the heartbeat effect as a 4895 look. On 500 ms frames, intensity 128 or above with custom 1 below 128 cuts on for one frame and stays off for the next three. Other 4895 looks cut on and fade out across the 30-frame loop.

A timed Heartbeat look that leaves out `builtin` still runs as 4895 when `sx` is 128, `ix` is 251, and `c1` is 20, the settings of the `5BF0FB14` strobe. Send `"builtin": 0` to keep plain Heartbeat.

When a post has a `magicband` object and an entry in its `seg` array sets `fx` to an MB effect, any `o1`, `o2`, or `o3` left out of that entry goes back to the effect's default. Gradient Smooth (`o2`) defaults to on and every other option defaults to off. This keeps an option from the previous look, such as Pulse Once, from turning into Chase Shuffle.

A strip of five pixels is the band: pixel 0 is the center and pixels 1-4 are the ring. Outer and inner roles do not fill that strip with one color.

The band renders 30 frames and plays that loop again. A wave that has not finished its cycle cuts back to the start of the loop. Smoothing on the last frame follows the wave to the end of that loop, so a fade that has gone dark stays dark until the loop restarts or the show ends. A random period is read once for each frame, and the random sequence repeats with the loop, except for Twinkle and Candle on a long strip.

## Segment roles

A look can give each segment a role. Send the roles with the look:

```json
{
  "on": true,
  "transition": 0,
  "seg": [{
    "id": 0,
    "fx": 223,
    "pal": 255,
    "sx": 32,
    "ix": 127,
    "c3": 0,
    "col": [[21, 17, 4], [21, 18, 0]]
  }],
  "magicband": {
    "roles": [
      { "id": 0, "role": "outer" },
      { "id": 1, "role": "inner" }
    ]
  }
}
```

| Role | Meaning |
|------|---------|
| `all` or `walk` | Default. The segment walks the five LEDs |
| `outer` | Ring color on a ring look, Solid, or twinkle. Chase and a Color Mix chase still walk all five colors |
| `inner` or `center` | Center color on a ring look, Solid, or twinkle. Chase and a Color Mix chase still walk all five colors |
| `0` or `band0` | LED 0, center |
| `1`, `topRight`, or `band1` | LED 1 |
| `2`, `bottomRight`, or `band2` | LED 2 |
| `3`, `bottomLeft`, or `band3` | LED 3 |
| `4`, `topLeft`, or `band4` | LED 4 |

`id` is the WLED segment id. Several segments may share a role. A bound segment fills with that one LED. Twinkle, Wand, Dot, Gradient with an offset, and stepped Color Mix with an offset above 5 still paint every pixel, using that LED's colors.

A body that includes `seg` and leaves out `magicband.roles` clears the roles. Send the roles on every look that needs them. `GET /json/state` returns the roles that are not `all`.

Roles are not saved across a reboot.

Without roles, a ring look uses the center pixel range from the usermod settings, `centerStart` and `centerStop`. Equal values turn that split off. The other pixels are the ring. Those settings are stored in the usermod config as `magicband.centerStart` and `magicband.centerStop`.

## Show timing

A look can carry the band's show window. Send either the raw timing bytes or the decoded fields:

```json
"magicband": {
  "v0": 0,
  "v1": 6,
  "plays": 6,
  "frame": 0,
  "fade": 0,
  "hold": 0,
  "delay": 0
}
```

| Field | Meaning |
|-------|---------|
| `v0` | Raw byte. Bits 7-6 are hold, bits 5-0 are start delay in 20 ms steps |
| `v1` | Raw byte. Bits 7-6 are the frame, bits 5-4 are the fade, bits 3-0 are plays. `0` means 100 ms frames, 1 play, no fade |
| `plays` | 1-15. `0` leaves the look up until the next packet |
| `frame` | 0-3, the band frame above |
| `fade` | 0, 1, 2, or 3 for 0, 0.5, 1, or 2 seconds |
| `hold` | Same scale as fade |
| `delay` | Start delay in 20 ms steps, 0-63 |
| `duration` | On-time in milliseconds. Omit it, or send `0`, to leave the look up |

Decoded fields override the raw bytes. The show runs for the start delay, then 30 frames times the play count, then the hold, then the fade, and ends dark. If `plays` is omitted, the look stays up until the next packet.

`duration` is a wall-clock on-time. When it is greater than 0, the look runs for that many milliseconds after the start delay, then fades or cuts to black. `fade` 0 or omitted cuts to black. `fade` 1, 2, or 3 fades over 0.5, 1, or 2 seconds after the duration ends. `plays` and `hold` stay in the API for packet-style timing and are ignored for that command's on-time.

```json
{
  "on": true,
  "transition": 0,
  "seg": [{ "id": 0, "fx": 223, "pal": 255, "sx": 64, "ix": 127, "col": [[21, 17, 4], [21, 18, 0]] }],
  "magicband": { "duration": 3000, "fade": 1 }
}
```

A later look command restarts the MagicBand effect from the beginning and restarts the duration timer. Stock WLED effects are left alone. The reset covers `firstFx` through `firstFx + 10`.

A body that includes `seg` and leaves out the timing fields clears the window.

`GET /json/state` returns `duration` while a duration window is active.

## Example

Chase the five palette colors. Replace the host, and replace `fx` and `pal` with the values from `/json/info`.

```text
POST /json/state
```

```json
{
  "on": true,
  "transition": 0,
  "seg": [{
    "id": 0,
    "fx": 223,
    "pal": 255,
    "sx": 64,
    "ix": 127,
    "c3": 0,
    "col": [[21, 17, 4], [21, 18, 0]]
  }]
}
```

This posts no roles, so the segment walks the five colors. Add `magicband.roles` when each segment should show one LED or one zone.

Hold one palette color on the whole strip. `fx` is `firstFx + 10`.

```json
{
  "on": true,
  "transition": 0,
  "seg": [{
    "id": 0,
    "fx": 233,
    "pal": 255,
    "col": [[21, 255, 255], [255, 255, 255], [255, 255, 255]]
  }],
  "magicband": { "roles": [] }
}
```

Five palette colors, one per band LED. Bind each segment to roles `0` through `4`, or leave roles empty on a five-pixel strip.

```json
{
  "on": true,
  "transition": 0,
  "seg": [{
    "id": 0,
    "fx": 233,
    "pal": 255,
    "col": [[7, 7, 17], [7, 17, 255], [255, 255, 255]]
  }],
  "magicband": { "roles": [] }
}
```
