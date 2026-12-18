# Grey cards: one exposure standard per light

A grey card is a calibration scene with one right answer. Three `matte` patches, 4%, 18% and 90% grey, face the camera
in an empty scene, so no light bounces. Each RIB sets `Exposure 1 2.2`, so a patch of linear value v reads
`255 * v^(1/2.2)`: the 18% patch lands on 117, photographic middle grey. Every gman renderer reads each card whose light
it renders at that value.

gman's light `intensity` is the radiance a white Lambert surface returns. A patch's linear value is
`Cs * (Ka * ambient + Kd * (sun + point * cos θ / d²))`, with `Ka` and `Kd` 1 except where a card says otherwise. The
patches sit at z = 0, centred at x = −1.1, 0 and 1.1, each 1 unit square, and the camera at `Translate 0 0 5`.

## The cards

8-bit targets, black / grey / white.

| Card | Light | Target |
|---|---|---|
| `greycard_sun.rib` | distant, intensity 1, normal incidence | 59 / 117 / 243 |
| `greycard_point.rib` | point, intensity 9, 3 units in front of the centre patch | 54 / 117 / 223 |
| `greycard_ambient.rib` | ambient 1 | 59 / 117 / 243 |
| `greycard_sun_ambient.rib` | distant 0.5 and ambient 0.5 | 59 / 117 / 243 |
| `greycard_ambient_ka.rib` | ambient 1, `Ka` 0.5 | 43 / 85 / 177 |
| `greycard_ambient_box.rib` | ambient 1, camera and card inside a closed black box | 59 / 117 / 243 |

The point card's outer patches sit 1.1 off axis, so they receive `cos θ / d²` = 0.828 of the centre's irradiance: 54 and
223 for the black and white patches against 59 and 243 under a flat light.

## Render a card

Each RIB names its own display, `greycard_<card>.tif`, so a render lands in the working directory:

```sh
gman -r gmanzbuffer greycard_sun.rib
gman -r gmanraytracer greycard_sun.rib
gman -r gmanpathtracer greycard_sun.rib
```

Radiosity is the ray tracer with the radiosity pass named in a frame file:

```sh
printf 'Option "render" "string indirect" ["radiosity"]\nReadArchive "greycard_sun.rib"\n' > frame.rib
gman -r gmanraytracer frame.rib
```

`tests/greycard_test.cpp` renders every card under all four renderers, the area cards under the ray tracer, the radiosity
frame and the path tracer, and holds the mean of a 5 × 5 pixel box at each patch's centre to its target within one 8-bit
level. The box's centre pixel lies half a pixel right of and below the patch's centre, so each target is the closed form
evaluated there: (−1.0737, −0.0182), (0.0182, −0.0182) and (1.1101, −0.0182) for the black, grey and white patches.

## The area-light cards

Each area card holds one emitter, an `AreaLightSource` over a sphere, a disk or a polygon, and the three patches. A
patch's linear value is `Cs * Kd * L * F`, with `L` the emitter's intensity and `F` the form factor from the point on the
patch to the emitter, the patch's normal facing the camera. With the point as origin and `h` the emitter's distance in
front of the card:

- a disk of radius `r` parallel to the card, its centre offset `a` across it:
  `F = (1 - (a² + h² - r²) / sqrt((a² + h² + r²)² - 4 a² r²)) / 2`; on the axis `F = r² / (h² + r²)`;
- a sphere of radius `R` whose centre lies `D` from the point, at angle θ from the card's normal: `F = (R / D)² cos θ`,
  exact while the sphere lies wholly in front of the card;
- a rectangle parallel to the card, spanning [x0, x1] × [y0, y1] across it:
  `F = (f(x1, y1) - f(x0, y1) - f(x1, y0) + f(x0, y0)) / (2π)`, with `X = x / h`, `Y = y / h` and
  `f = X / sqrt(1 + X²) · atan(Y / sqrt(1 + X²)) + Y / sqrt(1 + Y²) · atan(X / sqrt(1 + Y²))`.

Each shape has a near card and a far card. The near emitter sits 2 units in front of the card and 2 above its centre,
beyond the frame's top edge, so it hides no patch. The far emitter is small and sits on the axis just behind the
camera's eye, at small camera-space coordinates while the card's reach 5: far from the card, where a shadow ray's
rounding error is largest. Each disk and square lies parallel to the card, which keeps its form factor closed.

Each intensity is the whole number nearest `1 / F` at the 18% patch's read point, so that patch reads 117 on every card,
as on `greycard_sun.rib`. Each card sets `Option "raytracer" "integer lightsamples" [64]` and `Option "pathtracer"
"integer samples" [64]`, which hold each reading within 0.15 of its exact level.

| Card | Emitter, world coordinates | Intensity | Target |
|---|---|---|---|
| `greycard_disk_near.rib` | disk, radius 0.5, centre (0, 2, −2) | 64 | 52 / 117 / 214 |
| `greycard_disk_far.rib` | disk, radius 0.1, centre (0, 0, −5.1) | 2602 | 57 / 117 / 233 |
| `greycard_sphere_near.rib` | sphere, radius 0.5, centre (0, 2, −2) | 46 | 54 / 117 / 221 |
| `greycard_sphere_far.rib` | sphere, radius 0.1, centre (0, 0, −5.2) | 2704 | 57 / 117 / 236 |
| `greycard_polygon_near.rib` | square, side 1 at z −2, x −0.5…0.5, y 1.5…2.5 | 50 | 52 / 117 / 214 |
| `greycard_polygon_far.rib` | square, side 0.2 at z −5.1, x −0.1…0.1, y −0.1…0.1 | 2044 | 57 / 117 / 233 |

The z-buffer renders no area light: it logs that an `AreaLightSource` has no effect, and every area card reads black
under it. Only the ray tracer, the radiosity frame and the path tracer read these cards. The radiosity pass gathers every
light except an area light, so it adds no indirect light from an area emitter, and the frame reads the ray tracer's direct
value.

## The path tracer's ambient term

The path tracer reads an `ambientlight` as the shader's ambient term, `Ka * Cs * L`, the term the other renderers read.
`greycard_ambient_ka.rib` reads 43 / 85 / 177, `Ka` applied, and `greycard_ambient_box.rib` reads 59 / 117 / 243, the
closed box no hindrance, each within a level of its target. `greycard_ambient_ka_pathtracer` and
`greycard_ambient_box_pathtracer` hold the path tracer to both targets like any other card.
