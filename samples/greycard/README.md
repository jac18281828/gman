# Grey cards: one exposure standard per light

A grey card is a calibration scene with one right answer. Three `matte` patches, 4%, 18% and 90% grey, face the camera
in an empty scene, so no light bounces. Each RIB sets `Exposure 1 2.2`, so a patch of linear value v reads
`255 * v^(1/2.2)`: the 18% patch lands on 117, photographic middle grey. Every gman renderer must read each card at that
value.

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

`tests/greycard_test.cpp` renders every card under all four renderers and holds the mean of a 21 × 21 pixel box at each
patch's centre to its target within one 8-bit level.

## The path tracer's two pins

The path tracer's ambient dome reads `Kd` where the RenderMan ambient term reads `Ka`, and a closed box hides the dome.
`greycard_ambient_ka.rib` reads 59 / 117 / 243 under the path tracer, ignoring `Ka`; `greycard_ambient_box.rib` reads
0 / 0 / 0, the dome shut out. `greycard_ambient_ka_pathtracer` and `greycard_ambient_box_pathtracer` assert the target
and carry `WILL_FAIL`, so they pass while the path tracer is wrong and fail once it is right. Replacing the dome with the
shader's own ambient term removes both pins.
