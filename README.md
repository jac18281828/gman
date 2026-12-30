# GMAN — Realistic RenderMan Renderer

[![ci](https://github.com/jac18281828/gman/actions/workflows/ci.yml/badge.svg)](https://github.com/jac18281828/gman/actions/workflows/ci.yml)
[![platforms](https://github.com/jac18281828/gman/actions/workflows/platforms.yml/badge.svg)](https://github.com/jac18281828/gman/actions/workflows/platforms.yml)
[![memory](https://github.com/jac18281828/gman/actions/workflows/memory.yml/badge.svg)](https://github.com/jac18281828/gman/actions/workflows/memory.yml)
[![clang-tidy](https://github.com/jac18281828/gman/actions/workflows/clang-tidy.yml/badge.svg)](https://github.com/jac18281828/gman/actions/workflows/clang-tidy.yml)

Begun in [1999](https://gman-toolkit.sourceforge.net), revived in [2026](https://2ad.com/gman.html).

[![gman's path-traced render of samples/vase.rib](samples/vase.png)](https://2ad.com/gman.html)

*GMAN is at it again!* — `samples/vase.rib`, path traced by `gman`.

## Install

GMAN ships as a tarball for Linux x86_64, Linux arm64 and macOS arm64, and as a zip for Windows
x86_64, on the [releases page](https://github.com/jac18281828/gman/releases). To install the zip or
build gman on Windows, see [Windows](#windows). On Linux and macOS, install dependencies as
follows.

On Linux:

```sh
sudo apt-get install libtiff-dev libpng-dev libjpeg-dev zlib1g-dev
```

On macOS:

```sh
brew install libtiff libpng jpeg
```

Download the tarball for your platform, unpack it, `cd` into the folder and run the installer:

```sh
tar xzf gman-X.Y.Z-linux-x86_64.tar.gz
cd gman-X.Y.Z-linux-x86_64
./install.sh
```

`install.sh` installs `bin/`, `lib/` and `include/`: the `gman` program, its plugins, three
libraries and their headers. The default install location is `/usr/local`. The installer runs the
installed `gman --version`, and on macOS clears the download quarantine from the files it wrote.

- `--prefix DIR` installs into `DIR`, for example `./install.sh --prefix "$HOME/.local"`.
- `./install.sh --uninstall` removes every file the install wrote and each directory it left empty.
- The list of installed files is saved in `share/gman/install_manifest.txt` under the prefix;
  installing over an earlier install first uninstalls it.
- `install.sh` leaves your `PATH` alone. When the prefix's `bin` is not on `PATH`, it says so.
- `samples/` stays in the unpacked folder, and the next sections render from it.

`lib/` holds three shared libraries; `libgman_ray` and `libgman_raster` build on `libgman`:

- `libgman`, the RenderMan interface, the RIB parser, the shader and renderer contracts and the
  image writers.
- `libgman_ray`, the ray geometry, the BVH, the emitters and the indirect-light pass seam that the
  ray tracer, the path tracer and the radiosity pass share.
- `libgman_raster`, the body, face and vertex model, the patch and polygon primitive factory and the
  polygon clipper that the z-buffer renderer uses.

The renderers and shaders sit beside them as `lib<name>.so` plugins, which `gman` loads by name. On
macOS a `lib<name>.so` in the directory you run `gman` from is loaded before any installed version,
so run `gman` on macOS from a folder that holds no older or development build of gman.

To build gman yourself and install it with CMake, see [Build from source](#build-from-source).

## Try it

From the unpacked folder:

```sh
gman -r gmanraytracer samples/vase.rib
```

That writes `vase.png` to the current directory, a quick ray-traced preview of
the picture above, in a few seconds.

The scene sets its own render options: `Format 1280 800`, `PixelSamples 2 2`,
`PixelFilter "catmull-rom" 4 4` and `Quantize "rgba" 255 0 255 0`. Catmull-Rom keeps edges sharper
than gman's default Gaussian filter, and the zero dither amplitude keeps the PNG small.

## Path trace it

Add one line to `samples/vase.rib` in the unpacked folder, under `PixelSamples 2 2`, and render it
through the path tracer:

```
Option "pathtracer" "integer samples" [64]
```

```sh
gman -r gmanpathtracer samples/vase.rib
```

That overwrites `vase.png` with a grainier version of the picture at the top. Sixty-four paths
through each of the four subpixels follow the light as it bounces off the walls, floor and table.
The path tracer renders rows on every core: about 40 seconds on a 64-core machine and one to two
minutes on a laptop, where the ray tracer takes a few seconds. The picture at the top traces 512
paths a subpixel, about five minutes on those 64 cores.

## Light it with area lights

`samples/materials.rib` sets four materials before a clay wall and lights them with two area
lights, a warm disk overhead and a small blue sphere lamp at the left:

```sh
gman -r gmanpathtracer samples/materials.rib
```

From the left: gold `shinymetal`, `glass`, a `mirror` that takes the wall's clay colour, and a
`plastic` torus. The overhead disk pools a soft shadow under each one. The scene traces 64 paths a
subpixel at 640 by 400, set by `Format` and `Option "pathtracer" "integer samples"` at the top of
the file.

The materials scene grew into its own example,
[still-life-material](https://github.com/jac18281828/still-life-material).

[![gman's path-traced still life: a gold-leaf ball, a glass ball, a potted cactus, a mirror ball and a blue torus on a marble floor](https://raw.githubusercontent.com/jac18281828/still-life-material/main/images/still-life.png)](https://github.com/jac18281828/still-life-material)

This rendering demonstrates what ray tracing and path tracing can do with transparency, reflection
and lenses. Both follow light by the laws of physics: the mirror ball reflects the scene around it,
and the glass ball bends light as a real lens does, so the cactus behind it appears upside down. The
gold leaf comes from a custom shader.

## Try the advanced rendering

`samples/desk.rib` has one light, a lamp under a cloth shade, and it stands behind the mug. A plain
ray trace follows light from the lamp alone, so the side of the mug that faces us stays dark. In a
real room, light also bounces off the desk and the walls. `--radiosity` works out that bounce light:

```sh
gman -r gmanraytracer samples/desk.rib
gman --radiosity --progress samples/desk.rib
```

| Ray traced | With radiosity |
|---|---|
| <img src="samples/desk/raytraced.png" width="400" alt="a desk by lamplight, the mug and book lost in shadow"> | <img src="samples/desk/radiosity.png" width="400" alt="the same desk with bounce light: a red mug of Yorkshire tea and Hamlet"> |

The second picture takes about six seconds on a 16-core laptop.
`gman -r gmanpathtracer samples/desk.rib` follows the same light another way and gives nearly the
same picture, with some grain.

`Option "radiosity" "float elementsize"`, above `WorldBegin`, sets the size of an element, a patch of
surface that takes one value of bounce light, on walls and meshes alike. It is an eighth of the
scene's largest side by default. A smaller size gives finer light and a slower solve.

`gman --progress`, or `Option "statistics" "integer progress" [1]` in the RIB, tells the renderer to
report on stderr any step that takes 2 seconds or longer. A line gives the percent finished, the time
elapsed and an estimate of the time left. A line comes when the percent passes a multiple of 25. It
comes at least 2 seconds after the step began and after the line before, and only while a second or
more is left. After 10 seconds without passing a multiple, lines come at multiples of 5, and later at
every percent. A last line says how long the step took. `-d` prints a line at every new percent.
The tracers count rows, the z-buffer counts surfaces and the radiosity solve counts how far its
unshot light has fallen toward convergence. The solve also reports each setup phase that takes 2
seconds or longer, writes a line at least once a minute while it shoots and estimates its time left
from its latest shots. A solve that will reach its shot cap first says so. A solve that converges
goes on to finish the dim surfaces, a step that reports its shots and no time left.

Next, try a subdivision surface, which turns a coarse cage of flat faces into a smooth shape. The mug
sample sets a cage beside its smooth surface, and the dice sample wraps a texture around two dice:

```sh
gman -r gmanraytracer samples/mug.rib
gman -r gmanraytracer samples/dice.rib
```

## Poke it

A scene is a text file, and one changed line changes the picture. Save this as `first.rib`, a red
plastic sphere on a tiled floor in front of a tiled wall. Run it from the unpacked folder, which
holds `samples/floor16.tif`, the tile texture:

```
Display "first.png" "file" "rgba"
Format 640 400 1
Projection "perspective" "fov" [30]
Clipping 0.5 50
Rotate -4 1 0 0
Translate 0 0 8
WorldBegin
LightSource "ambientlight" 1 "intensity" [0.2]
LightSource "distantlight" 2 "from" [-2 2 -3] "to" [0 0 0]
AttributeBegin
Surface "paintedplastic" "Ks" [0] "texturename" ["samples/floor16.tif"]
Color [0.8 0.74 0.63]
Polygon "P" [-8 -1 -8  8 -1 -8  8 -1 8  -8 -1 8]
  "st" [0 0  1 0  1 1  0 1]
AttributeEnd
AttributeBegin
Surface "paintedplastic" "Ks" [0] "texturename" ["samples/floor16.tif"]
Color [0.35 0.55 0.9]
Polygon "P" [-8 -1 5  -8 7 5  8 7 5  8 -1 5]
  "st" [0 0  0 1  1 1  1 0]
AttributeEnd
Surface "plastic" "Ks" [1] "roughness" [0.01]
Color [0.9 0.25 0.2]
Sphere 1 -1 1 360
WorldEnd
```

```sh
gman -r gmanraytracer first.rib
```

Then change one thing at a time and render again. Each picture starts from the file above.

| | |
|---|---|
| <img src="samples/poke/first.png" width="320" alt="a red plastic sphere on a tiled floor before a tiled blue wall"><br>**The start.** One distant light from the upper left: a hard shadow on the floor. A larger `roughness` spreads the sphere's highlight and a smaller `Ks` dims it. | <img src="samples/poke/glass.png" width="320" alt="the sphere in glass"><br>**Glass.** Make the red sphere's surface `Surface "glass"`. The ray tracer bends the tiles of the wall and floor through the sphere, upside down. |
| <img src="samples/poke/light.png" width="320" alt="the sphere lit from the right"><br>**Move the light.** `"from" [3 1 -3]` swings the light to the right and low: the shadow lengthens to the left and climbs the wall. | <img src="samples/poke/area.png" width="320" alt="the sphere under a disk area light"><br>**An area light.** Make the two edits below, and the shadow goes soft. |

An area light has size, so its shadow has a penumbra. Add this line above `WorldBegin`:

```
Option "raytracer" "integer lightsamples" [32]
```

Then replace the distant light's line with a disk that emits light:

```
AttributeBegin
  AreaLightSource "arealight" 2 "intensity" [14]
  Translate -1 2.5 -1
  Rotate 90 1 0 0
  Disk 0 1.2 360
AttributeEnd
```

Three ray tracer options trade time for quality, and each is set above `WorldBegin` as `lightsamples` is:

| Option | Default | What it sets |
|---|---|---|
| `"integer lightsamples"` | 4 for an area light, 16 for a dome light | Shadow rays per shading point; more rays mean less grain. One value sets both. |
| `"integer gathersamples"` | 16 | Directions that gather the glow of translucent cloth. Under radiosity, in a scene with cloth, every surface but mirror and glass gathers. At 0 the render is faster and light passes straight through the cloth. |
| `"float cutoff"` | 0.005 | The smallest share of a pixel for which a ray through glass or off a mirror is still traced, above 0 and at most 1. |

At the default `cutoff`, three stacked panes of glass read 2% dark and five 6%. At 0.0005 both read true to 0.3% and
faint reflections of bright lamps are kept. One glass ball then takes a little longer to render, and stacked panes that
fill the picture several times as long.

## What GMAN renders

- **Renderers.** The default `gmanzbuffer`, `gmanraytracer`, `gmanraytracer` with radiosity
  (`gman --radiosity`) and `gmanpathtracer`.
- **Geometry.** Polygons, the seven quadrics, bilinear and bicubic patches, and Catmull-Clark
  subdivision surfaces under every renderer; NURBS patches under the z-buffer. Per-vertex `"N"`
  shades smoothly.
- **Surfaces.** `matte`, `translucent`, `plastic`, `metal`, `shinymetal`, `glass`, `mirror` and
  `paintedplastic`, which takes texture, opacity and normal maps.
- **Lights.** Ambient, distant, point, spot, dome and area lights; a sphere, disk or polygon emits
  under both tracers, and the radiosity pass bounces its light.
- **Imager.** `background`, which fills each pixel's uncovered part.
- **Bounce light.** The path tracer, or a radiosity pass under the ray tracer: `gman --radiosity`,
  or `Option "render" "string indirect" ["radiosity"]` in the RIB. The pass carries a lamp's light
  through `translucent` cloth; light thrown by glass, mirrors and metal needs the path tracer.
- **Denoising.** `Option "pathtracer" "string denoise" ["atrous"]` smooths a path-traced image with
  an edge-avoiding filter.
- **Antialiasing.** `PixelSamples` through a box, triangle, Gaussian, Catmull-Rom or sinc filter.
- **Textures.** Maps written by `MakeTexture` and `MakeLatLongEnvironment`. Every renderer averages
  a texture over the pixel, and so do the shadows of the ray tracer and path tracer; what a mirror or
  glass shows is read at a single point. `Option "texture" "float width" [1]`, set above
  `WorldBegin`, scales the width it averages over: 0.5 is sharper, 2 softer and 0 reads a single
  point. Colour and opacity maps are averaged apart, so give the clear texels of a cut-out the colour
  of the strands beside them.
- **RIB.** Plain or gzip'd, with `ReadArchive`, from a file or, on macOS and Linux, from
  `/dev/stdin`.
- **Output.** TIFF at 8 bits, 16 bits or float, PNG and PNM at 8 or 16 bits, JPEG, and OpenEXR as an
  opt-in beta build option.

[RenderMan requests in GMAN](doc/ri-support.md) lists every request, whether gman reads it and
whether gman carries it out.

## Render

```sh
gman scene.rib                                   # z-buffer, the default
gman -r gmanraytracer scene.rib                  # reflection, refraction and shadows
gman -r gmanpathtracer --bit-depth 16 scene.rib  # path traced, 16-bit output
gman --radiosity scene.rib                       # ray tracer with bounce light
GMAN_RADIOSITY=1 gman scene.rib                  # the same, from the environment
gman --progress -vv scene.rib                    # progress lines, and what renders
```

`--radiosity` selects the ray tracer when `-r` names none, and fails under any other renderer, since
only the ray tracer hosts the radiosity pass.

| Flag | Prints |
|---|---|
| `-q`, `--quiet` | errors |
| none | errors and warnings |
| `-v`, `--verbose` | adds one line per image written: its name, renderer and time |
| `-vv` | adds the banner, the `Parsing` line and the scene settings |
| `-d`, `--debug` | everything |

The lines that name images go to stdout and every other message of a render goes to stderr, so a
script can take the list of finished images:

```sh
gman -v shot*.rib > images.txt
```

The image lands where the scene's `Display` names it, relative to the current directory, and
`gman --help` lists every flag. The Display parameter `"integer compressionlevel"` sets the zlib
level of a PNG, from 0 to 9 and 6 by default. A higher level writes a smaller file more slowly.

```
Display "first.png" "file" "rgba" "integer compressionlevel" [9]
```

## Build from source

Requires CMake 3.24 or newer, a C++20 compiler with `<format>` (GCC 13 or Clang 17 or newer),
libtiff, zlib and CLI11 2.4 or newer. CMake uses an installed CLI11 and otherwise downloads a pinned
release at configure time, checked by its SHA-256. libpng and libjpeg are optional: a build without
one rejects that `Display` extension with `RIE_BADFILE`, and `gman --version` lists the drivers
compiled in. The steps below are for macOS and Linux; for Windows, see [Windows](#windows).

On Linux, install the libraries first:

```sh
sudo apt-get install cmake libtiff-dev libpng-dev libjpeg-dev zlib1g-dev libcli11-dev
```

On macOS, `brew install cli11` installs CLI11.

```sh
cmake --preset dev
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

`AGENTS.md`'s Tests section covers the test layout, adding a new test and
golden-image regeneration; its Completion Gates section lists the local
gates, and says CI covers the rest.

`samples/vase.rib`'s `Display` writes PNG, which needs libpng at build
time: without it, `gman samples/vase.rib` rejects the scene with
`RIE_BADFILE`; install libpng and reconfigure with `-DGMAN_WITH_PNG=ON` to
fix it.

To install into a prefix:

```sh
cmake --install build --prefix /usr/local --strip
```

`--strip` drops the symbol table and any debug information from the installed binaries and plugins.
The installed prefix carries `bin/gman`, the three libraries and a CMake package. A program
links gman with `find_package(gman CONFIG REQUIRED)` and
`target_link_libraries(app PRIVATE gman::gman)`, and includes
`<gman/ri.h>`. It adds `gman::gman_ray` when it uses the ray geometry, the BVH, the emitters or the
indirect-light pass seam, and `gman::gman_raster` when it uses the body, face and vertex model, the
patch and polygon primitive factory or the polygon clipper. Link gman from C, below, walks through a
full example.

To remove what `cmake --install` wrote, delete the files CMake recorded:

```sh
xargs rm < build/install_manifest.txt
```

### Build with OpenEXR

OpenEXR is opt-in. Install OpenEXR 3.1 or a later 3.x (`libopenexr-dev` with apt, `openexr` with Homebrew)
and configure with it on:

```sh
cmake --preset dev -DGMAN_WITH_EXR=ON
```

Such a build writes `Display "x.exr"` as 32-bit float RGBA when `Quantize` is omitted or its `one` is
0, so a path-traced image keeps radiance above 1. Any other `one` stops the file at `WorldBegin` with
`RIE_INCAPABLE`, since EXR does not quantize. The build needs OpenEXR at run time, and release
tarballs carry no EXR driver.

OpenEXR output is beta. The driver writes linear floats correctly, but gman reads sRGB-encoded textures
and colours as linear, so an EXR looks washed out in a colour-managed viewer. Colour management
([#12](https://github.com/jac18281828/gman/issues/12)) will fix it.

### Development container

A devcontainer lives in `.devcontainer/`, carrying the same toolchain CI
uses: both gcc and clang, the sanitizers, valgrind, yamlfmt and commitlint.
Open the repo in VS Code and choose "Reopen in Container".

## Write a shader

Surface shaders are C++ plugins that gman loads at run time. A shader
subclasses `GMANSurfaceShader`, whose header documents the contract, and
`gman::BSDF` in `gmanbsdf.h` describes how a surface scatters light.
Start from `shaders/matte/matte.cpp`, the RISpec's matte shader.

Build a shader in-tree in its own folder, `shaders/myshader/`, holding
`myshader.cpp` and a `CMakeLists.txt`:

```cmake
gman_add_plugin(gman_myshader myshader.cpp)
set_target_properties(gman_myshader PROPERTIES OUTPUT_NAME "myshader")
```

Add `add_subdirectory(shaders/myshader)` beside the others in the root
`CMakeLists.txt`.

`Surface "myshader"` then loads `libmyshader.so`, the name `OUTPUT_NAME`
gives it. The installed package exports no `gman_add_plugin`, but it ships
`<gman/gmanshaderparams.h>`, whose functions return a parameter by name,
declared or inline. An out-of-tree shader builds as a `MODULE` library
linking `gman::gman`, with CMake's default module prefix and suffix, as
`tests/install/CMakeLists.txt` does. gman loads a plugin built for its own
minor version and refuses any other, so an author rebuilds when the minor
version changes.

## Link gman from C

A C program calls the same RenderMan interface through `<gman/ri.h>`. This
one renders a lit sphere:

```c
#include <gman/ri.h>

int main(void) {
  RiBegin(RI_NULL);
  RiDisplay("sphere.tif", RI_FILE, RI_RGBA, RI_NULL);
  RiTranslate(0, 0, 5);

  RiWorldBegin();
  RiLightSource("ambientlight", RI_NULL);
  RiSphere(1, -1, 1, 360, RI_NULL);
  RiWorldEnd();

  RiEnd();
  return 0;
}
```

```cmake
cmake_minimum_required(VERSION 3.21)
project(sphere LANGUAGES C)

find_package(gman CONFIG REQUIRED)

add_executable(sphere sphere.c)
target_link_libraries(sphere PRIVATE gman::gman)
```

Configure against the installed prefix, build and run:

```sh
cmake -S . -B build -DCMAKE_PREFIX_PATH=/usr/local
cmake --build build
./build/sphere
```

This writes `sphere.tif` in the current directory. gman prints its errors and warnings to stderr.

## The GMAN project

```
include/       libgman's header files, including ri.h
libgman/       the core library, gman: RIB parser, RI state machine, image writers
libgmanray/    gman_ray: ray geometry, BVH, emitters and the indirect-light pass seam
libgmanraster/ gman_raster: the body, face and vertex model, the polygon clipper
libgmanrib/    the RIB-writer plugin RiBegin("x.rib") loads, not yet trustworthy
renderers/     loadable rendering modules -- zbuffer, raytracer and pathtracer; radiosity,
               the radiosity pass the ray tracer loads
shaders/       loadable shading modules
gman/          the gman command line utility
samples/       demo scenes and their renders
tests/         the test suite and its RIB corpus
doc/           the RenderMan request table and the 1999 design document
```

`tests/rib/` holds 242 more scenes, the test suite's own and its corpus.

## Example projects

Three scene repositories build against an installed gman and take a RenderMan project from RIB to
finished render. Each README shows how to render it.

- [still-life-material](https://github.com/jac18281828/still-life-material), the path-traced still
  life above, with its procedural textures and an out-of-tree gold-leaf shader.
- [venus](https://github.com/jac18281828/venus), the Birth of Venus as a dense triangle mesh, with
  several shots, a turntable animation and a timing of the z-buffer against the ray tracer.

  [![Venus in her sundress on the plinth, from the venus project](https://raw.githubusercontent.com/jac18281828/venus/main/docs/full.png)](https://github.com/jac18281828/venus)

- [teapot](https://github.com/jac18281828/teapot), the Utah teapot in RenderMan, path traced.

  [![The Utah teapot on display in Mountain View, from the teapot project](https://raw.githubusercontent.com/jac18281828/teapot/main/docs/museum.png)](https://github.com/jac18281828/teapot)

## Further reading

- [The RenderMan Interface Specification 3.2](https://paulbourke.net/dataformats/rib/RISpec3_2.pdf),
  the RIB and C API gman implements.
- Other RenderMan-compatible renderers: Pixar's
  [RenderMan](https://renderman.pixar.com), [3Delight](https://www.3delight.com),
  [Aqsis](https://github.com/aqsis/aqsis) and [Pixie](https://sourceforge.net/projects/pixie/).
- [Physically Based Rendering](https://pbr-book.org), the reference for gman's path tracer, and
  [Veach's thesis](https://graphics.stanford.edu/papers/veach_thesis/), where multiple importance
  sampling comes from.
- [Open Shading Language](https://github.com/AcademySoftwareFoundation/OpenShadingLanguage), the
  shading language production renderers adopted after RenderMan's own.

## Contributing

Bug reports, fixes and scenes that render wrong are all welcome. For a rendering bug the `.rib`
file is the reproduction: attach it and the image you got.
[CONTRIBUTING.md](CONTRIBUTING.md) covers pull requests, the three checks to run before you push,
Conventional Commits and the rebase-only history. `AGENTS.md` briefs an AI agent working in the
tree.

## License

GMAN is free software: you may use, change and share it under the GNU Lesser General Public License,
version 2.1 or later. [`COPYING`](COPYING) holds the full text.

## Benchmark

`bench/bench.sh` times the whole machine on `samples/materials.rib`. The script renders a queue of
independent copies, one per core at a time, and reports renders a minute. Build the release preset
first, which links with link-time optimization where the toolchain supports it (`-DGMAN_LTO=OFF`
turns it off), then run it:

```sh
cmake --preset release && cmake --build --preset release
bench/bench.sh
```

It prints the median of three runs and a pixel checksum that every render must share. Close heavy
programs first: a competing build slows a run by a third.

| Machine | Cores | Threads | Renders a minute |
|---|---|---|---|
| Apple M5 Max | 12 performance + 6 efficiency | 18 | 36 |
| Apple M3 Max | 12 performance + 4 efficiency | 16 | 28 |
| AMD EPYC 9R45 | 16 | 16 | 22 |

Add a row for your machine with a pull request.

## Windows

Install GMAN on Windows from the release zip, or build it from source with Visual Studio and install
it with CMake. Every command here is PowerShell.

### Download

Download `gman-X.Y.Z-windows-x86_64.zip` from the
[releases page](https://github.com/jac18281828/gman/releases). The zip needs the latest
[Microsoft Visual C++ Redistributable for x64](https://learn.microsoft.com/cpp/windows/latest-supported-vc-redist).
Extract it into Windows' per-user programs folder, which needs no administrator rights, put its
`bin` folder on `PATH` for the session and render `samples/vase.rib` from the extracted folder:

```powershell
Expand-Archive "$env:USERPROFILE\Downloads\gman-X.Y.Z-windows-x86_64.zip" -DestinationPath "$env:LOCALAPPDATA\Programs"
cd "$env:LOCALAPPDATA\Programs\gman-X.Y.Z-windows-x86_64"
$env:PATH = "$PWD\bin;$env:PATH"
gman -r gmanraytracer samples/vase.rib
```

That writes `vase.png` to the extracted folder, the ray-traced preview from [Try it](#try-it).

The zip runs from wherever it is extracted, since `gman.exe` loads each plugin, `<name>.dll`, from
its own folder. Its `bin\` holds `gman.exe`, `gman.dll`, `gman_ray.dll`, `gman_raster.dll`, every
plugin and the vcpkg DLLs they import; `licenses\` holds gman's licence and the licence of each
library whose DLL ships.

To build from source instead, continue below.

### Install

Install these first:

- Visual Studio 2026 with its C++ tools.
- A standalone CMake, 4.2.2 or newer, on `PATH`. CMake 4.2 is the first release with the Visual
  Studio 2026 generator, and 4.2.2 is the first whose dependency scan searches Visual Studio 2026.
- Git.
- [vcpkg](https://github.com/microsoft/vcpkg), which supplies zlib, libpng, libtiff, libjpeg-turbo
  and CLI11. Install it as its README directs.

Set `VCPKG_ROOT` to vcpkg's folder, install the libraries, build and install:

```powershell
git clone https://github.com/jac18281828/gman
cd gman
$env:VCPKG_ROOT = 'C:\vcpkg'
& "$env:VCPKG_ROOT\vcpkg.exe" install zlib libpng tiff libjpeg-turbo cli11 --triplet x64-windows
cmake --preset windows "-DCMAKE_TOOLCHAIN_FILE=$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" -DVCPKG_TARGET_TRIPLET=x64-windows
cmake --build --preset windows
cmake --install build-windows --config Release --prefix "$env:LOCALAPPDATA\Programs\gman"
```

The result is an x64 Release build with tests off, in `build-windows\Release\`, and an install in
`$env:LOCALAPPDATA\Programs\gman`, Windows' per-user programs folder, which needs no administrator
rights (CMake's default prefix, `C:\Program Files\gman`, does). Its `bin\` holds `gman.exe`,
`gman.dll`, `gman_ray.dll`, `gman_raster.dll`, every plugin as `<name>.dll` and the vcpkg DLLs they
import. With vcpkg's libpng and libjpeg-turbo, the PNG and JPEG drivers build with no further
option. For clang-cl, use the `windows-clang-cl` preset in both `cmake` commands that name a preset;
its build folder is `build-windows-clang-cl\Release\`, and `build-windows-clang-cl` is the folder
`cmake --install` is given.

### Run

The installed `gman.exe` runs as is from `$env:LOCALAPPDATA\Programs\gman\bin\`, beside `gman.dll`,
`gman_ray.dll`, `gman_raster.dll`, every plugin as `<name>.dll` and vcpkg's runtime DLLs. Put that
folder on `PATH` for the session and render `samples/vase.rib` from the repository root:

```powershell
$env:PATH = "$env:LOCALAPPDATA\Programs\gman\bin;$env:PATH"
gman -r gmanraytracer samples/vase.rib
```

That writes `vase.png` to the current directory, the ray-traced preview from [Try it](#try-it).

The options in [Render](#render) carry over. On Windows `/` introduces an option as `-` does, and
option names match in any case, so `-r gmanraytracer`, `/r:gmanraytracer`, `/radiosity` and
`/RADIOSITY` all work.

`gman` loads each plugin, `<name>.dll`, from the folder that holds `gman.exe`, whatever the working
directory. `-r gmanraytracer` loads `gmanraytracer.dll` and `Surface "matte"` loads `matte.dll`. A
shader built in-tree, as in [Write a shader](#write-a-shader), lands in `build-windows\Release\`.
The install rules install only the targets the root `CMakeLists.txt`'s `install(TARGETS …)` calls
name, so `Surface "myshader"` loads `myshader.dll` when the `gman.exe` beside it in that folder
runs.
