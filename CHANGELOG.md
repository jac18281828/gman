# Changelog

1.10.3 (2026-12-31)

**Incremental.** `gman` reads a scene from a pipe, the path tracer draws coloured `Opacity` with far fewer bright specks and a command that renders several files needs less memory.

**Fixed**

* `gman /dev/stdin` and a named pipe draw the scene they are given, plain or gzip'd, where a short scene read as empty, a long one lost its start and a named pipe hung. `gman` reads a pipe 64 KiB at a time, so a program that writes one frame and waits gets its picture once it writes more or closes the pipe
* A directory given as a scene, as in `gman .`, or to `ReadArchive` stops with an error and exit status 1, where it read as an empty scene and `gman` exited 0 (#242)
* A gzip'd scene is read as a stream, so its size has no 512 MB limit and a large one takes far less memory. A damaged one stops with `cannot read`, the file and the reason, after the requests before the damage have run
* The path tracer draws coloured `Opacity`, such as a sheet of blue film, with far fewer bright specks and the same brightness; coloured sheets lit by a lamp keep most of theirs
* A `"float eta"` above 0 and below 1 on `plastic`, `paintedplastic` or `translucent` counts as 1, so the surface returns no more light than arrives. Such a coat has no highlight in the ray tracer and the path tracer, and `BSDFBuilder::addCoat` clamps the index of a coat to [1, 100]
* A command that renders several files or frames takes about as much memory as its largest picture needs, in every renderer. Two files of 3000 by 3000 pixels peak at 2.4 GB in place of 3.5 GB in the z-buffer, and two of 2000 by 2000 at 0.65 GB in place of 1.1 GB in the path tracer
* The z-buffer warns once a run that it draws shapes with an `AreaLightSource` without their light, where it repeated the warning for later files and frames that had no area light
* Under `--radiosity`, a shader plugin that reflects more light than arrives gives the warning `Radiosity: a surface's reflectance is outside [0, 1]; this frame has no bounce light.`, where the message named radiosity twice

1.10.2 (2026-12-29)

**Incremental.** Every renderer averages a texture over the area a pixel or a sample covers, so distant hair, text and floors no longer break into speckle, radiosity lights a dim room beside a bright one, and `gman` says why a file makes no picture.

**New**

* `Option "texture" "float width" [1]` scales the area that a texture is averaged over, for the whole scene: 0.5 is sharper, 2 is softer and 0 reads each texture at one point, as 1.10.1 did

**Fixed**

* The z-buffer, the ray tracer and the path tracer average a texture over the area a pixel or a sample covers, where they read it at one point; what a mirror or glass shows is still read at one point. Near text and hair soften a little in the z-buffer. Hair whose clear texels are white gets a light fringe; give clear texels the colour of the strands beside them. Textured scenes take up to about 10% more CPU time, and a floor seen to the horizon about 24% more in the ray tracer
* Under `--radiosity`, a dim room beside a much brighter surface, such as the inside of a sunlit house, gets its bounce light, which was partly or wholly missing. A small scene of this kind takes up to twice as long, and a closed vessel about 1.5 times
* Under `--radiosity`, a closed room solves in 11% to 18% less time
* `gman --progress` prints nothing for a step that ends within 2 seconds, then lines at round percents, at least 2 seconds apart, where it could print up to 100 lines at the end of a render; `-d` prints every line
* The warning for a request out of its place names the request and where it belongs, as in `Sphere is outside WorldBegin and WorldEnd; the request is ignored.`, where it said `Invalid mode for procedure`
* `gman` warns that a file with no `WorldBegin` makes no picture, where it exited 0 in silence; the exit status stays 0, and a file that makes a texture or an environment map gets no warning
* `samples/desk.rib` writes its texture into `samples/desk`, beside the source, where it left `bamboo.tex` in the current directory

1.10.1 (2026-12-28)

**Incremental.** Radiosity solves dense meshes in seconds and spreads its bounce light more accurately, the z-buffer draws large and curved shapes sharp and the tracers no longer draw black pixels at outlines or beside the edges of a dense mesh.

**Fixed**

* The ray and path tracers light the outline of a mesh with smooth vertex normals as they light the surface beside it, where they drew black pixels; the thin dark band that 1.9.0 announced is gone. A very coarse smooth shape, such as a cube with averaged corner normals, brightens toward its edges (#225)
* A small polygon far from the camera keeps its true normal, so the ray tracer lights a dense mesh evenly, where it drew black pixels beside some of its edges
* `gman --radiosity` finishes on a dense mesh: the faces of a mesh that are smaller than `Option "radiosity" "float elementsize"` share elements of that size, so a dense mesh solves in seconds, and a smaller value gives it finer bounce light
* Under `--radiosity`, a point, spot, distant or dome light lights each element over its whole area, so a lamp close to a surface gives the bounce light that the path tracer finds
* Under `--radiosity`, bounce light is smooth round a coarse curved mesh, which showed its facets, and light on one side of a thin tube stays on that side
* Under `--radiosity`, a shape that stands just in front of a wall no longer darkens a whole element of it. An object about the size of an element loses the shadow at its foot from the bounce light, and a floor mesh that runs on under a wall between a lit room and a dark one shows a bright band there; a smaller `elementsize` cures both
* The radiosity solve stops when about 1% of its bounce light is still to come, and its progress line estimates the time left from the latest shots
* A light too bright to represent can stop the radiosity solve with `Radiosity: the light is not finite; this frame has no bounce light.`, and the frame renders without bounce light
* The z-buffer shades a large polygon once a pixel at `ShadingRate 1`, however large it is, so its texture is sharp, and draws quadrics and patches round. Such shapes cost more memory and time: a house of 15 textured rooms at 1920 by 1080 takes about 1.8 GB and 4.4 s of CPU in place of 0.35 GB and 1.1 s. A higher `ShadingRate` lowers the cost, and one far below 1 with many samples a pixel raises it (#129)
* A large shape placed far off keeps its plane, so a large see-through area light lights a scene as the same light made opaque does
* The path tracer renders faster, since it copies no light list to read a material or an opacity; `gman::bsdf` and `gman::opacity` give a surface shader whose `definesBSDF()` is true an empty `GMANSurfaceEnv::lights`

1.10.0 (2026-12-27)

**Breaking.** Rebuild every plugin and program that links gman, turn each `Disk` lamp round and read messages from stderr: this release draws subdivision surfaces in every renderer, faces a disk the way the RenderMan specification does and prints only errors and warnings unless asked for more.

**Breaking changes**

* A `Disk` faces +z, and -z for a negative `thetamax`, with `v` 0 at the rim and 1 at the centre, as the RenderMan specification has it. A disk lamp now shines the other way: add `Rotate 180 0 1 0` just before its `Disk 0 r 360`, and negate a height that is not 0. A disk that caps a glass solid, stands under `Sides 1` or carries a texture changes too (#197)
* `gman` prints errors and warnings alone by default. `-v` adds a line for each image written, `-vv` adds the version, each RIB file and the scene settings, `-q` prints errors alone and `-d` prints everything; `-i`, `--info`, `-w`, `--warning`, `-e` and `--error` are gone
* The lines that name the images written go to stdout, and every other message goes to stderr, so a script that read messages from stdout reads stderr
* Under `--radiosity`, every surface but `mirror` and `glass` gathers the glow of `translucent` cloth in the scene, so a surface lit through cloth is brighter and a directly lit one shows some grain; `Option "raytracer" "integer gathersamples"` trades that grain for time
* A scene file that holds the word `NaN` where a number belongs stops with an error, as `nan` and `inf` do
* The plugin interface changes, and every shader and renderer plugin rebuilds:
  * `gmanmath.h` no longer declares `GMANMin`, `GMANMax` and `GMANClamp`; use `std::min`, `std::max` and `std::clamp`, or `std::fmin` and `std::fmax` to ignore a NaN
  * `gmanbbox.h`, `gmanocclude.h`, `gmanprimitive.h`, `gmanprimitives.h`, `gmanray.h`, `gmanraybbox.h`, `gmanshaderparams.h` and `gmanworld.h` no longer include `gmanmath.h`; a file that uses `GMANRadians`, `GMANMod`, `GMANRound` or a bare `abs`, `sqrt` or `pow` includes it, or `gmanslapi.h`, which every shader base class brings
  * A displacement shader overrides `GMANDisplacementShader::displace(GMANDisplacementEnv const&) const`, which returns a `GMANDisplaced`, the moved point and an optional normal, in place of `computeP` and `computeN`
  * `GMANAttributes::setDisplacement` takes the `GMANTransform` current at the request as its fourth argument
  * `GMANPrimitiveFactory::getRSSubdivisionMesh`, `GMANSubdivisionMesh` and `GMANSubdivisionTag` are gone; a renderer plugin that overrides the method deletes its override
* A program that links gman gets errors and warnings on stderr by default and nothing on stdout; `info()` in `gmanlog.h` names the images written, and a plugin logs its settings through `verbose()`

**New**

* `SubdivisionMesh "catmull-clark"` draws in the z-buffer, the ray tracer and the path tracer, refined until it is smooth on screen, with the `hole`, `crease`, `corner` and `interpolateboundary` tags; `samples/mug.rib` shows a mug beside its cage
* A `SubdivisionMesh` takes `facevarying` `st`, `s`, `t`, `Cs` and `Os`, so a texture cut and unwrapped around a model follows its cuts; `samples/dice.rib` wraps one around two dice
* `gman --radiosity` bounces the light that a lamp sends through `translucent` cloth and shows bounce light through the cloth, so a room lit only through a cloth window is lit
* `samples/desk.rib` shows what bounce light adds to a desk by lamplight
* `GMANDisplacementEnv` has the `texture`, `noise`, `transform` and other built-in functions of `GMANSurfaceEnv` that need no light; no renderer moves a surface by its `Displacement` shader yet
* `gman::rayStart` in `gmanshading.h` gives the start of a ray that leaves a surface, so a renderer outside the tree starts a reflection or a bounce as the tracers do; it and `gman::shadowStart` take `SurfacePoint::I` as a unit vector

**Fixed**

* The ray and path tracers keep the edge where two walls meet dark when the light stands behind them, where the ray tracer drew a line of lit pixels; a ray-traced scene takes up to 5% more CPU time
* Each file that one `gman` command renders starts from the default state: the camera, options, attributes, declarations, textures and open blocks of one file no longer carry into the next, and a file that fails no longer stops the next from rendering
* A scene file that ends inside its world block stops with an error that names the line of its `WorldBegin`, where `gman` wrote no picture and exited 0
* A fault that stops a scene file prints as an error, where some printed as warnings
* `MakeTexture` and `MakeLatLongEnvironment` report a file they cannot write as an error, where `gman` warned, rendered without the map and exited 0
* A log file that cannot be opened gives a warning, and each log holds the `Parsing` line of its own file
* A `FrameAspectRatio` that differs from the `Format`'s gives the largest frame of that ratio that fits inside the `Format`, where the image could lose part of the picture (#196)
* A `Format` width or height of 0 or below takes its default on its own and leaves the other value alone
* The ray and path tracers draw a quadric with a negative `thetamax`, which they left out, and in every renderer its normal turns over with the sweep
* The ray and path tracers keep the `Cs`, `Os`, smooth `N` and `s` and `t` of a small polygon face, so a finely faceted model of small size renders in its own colour with a smooth surface
* Under `--radiosity`, a partly transparent surface reflects light in proportion to its `Opacity`, where it reflected all of it and passed the rest as well
* On arm64, gman rounds its arithmetic as on x86-64, so parallel vectors have an exact zero cross product; renders there change by rounding alone

1.9.1 (2026-12-25)

**Incremental.** Glass, mirrors and glossy surfaces render with far fewer stray bright specks, area lamps light a radiosity render and the z-buffer draws glass and mirrors.

**New**

* `gman --radiosity` bounces the light of area lamps, as it does the light of point, spot and distant lights, and warns when no direct light reaches a diffuse surface; set a lamp a little below a near-white ceiling, since one flush with it reads too bright
* `samples/vase.rib` shows metal, clear coats and spilled water in one file, and `samples/vasewater.rib` is gone

**Fixed**

* The path tracer renders a glossy surface lit through glass without the white specks that its light samples made; a scene under area or dome lights takes up to 14% longer, and one of many partly transparent surfaces about 40% longer (#180)
* The path tracer keeps the light of a long path through clear glass at its true value, so glass and mirrors show far fewer bright specks; a closed white scene takes longer (#180)
* The coat of `plastic`, `paintedplastic` and `translucent` takes its Fresnel reflectance at the half vector of the view and light directions, so under the tracers a dark surface shows no bright outline at grazing views (#180)
* The ray tracer gathers a `translucent` sheet's glow over 16 directions by default in place of 4, so cloth shows far fewer specks and a picture full of it takes about 25% longer; `Option "raytracer" "integer gathersamples" [4]` gives the former render (#180)
* The z-buffer shows what stands behind `glass`, with a highlight, and draws `mirror` as polished metal, where it drew both solid black (#178)

1.9.0 (2026-12-25)

**Breaking.** Rebuild every plugin and program that links gman, port shaders to `gman::BSDFBuilder` and expect ray-traced scenes to look different: the ray tracer lights a surface through the same material model as the path tracer, keeps stacked glass clear, turns a light behind cloth into a soft glow and renders glass and mirrors under area lights faster.

**Breaking changes**

* Under the ray tracer, as under the path tracer, `plastic`, `paintedplastic` and `translucent` take their highlight from a Fresnel coat of index `eta`, which reflects about 4% of the light head-on, and `Ks` scales the coat: a low `Ks` looks matte, and `"Ks" [1] "roughness" [0.02]` gives a bright, tight highlight; the z-buffer still adds a highlight of brightness `Ks`, so one scene shines there and looks matte under the tracers (#155)
* Under the ray tracer, as under the path tracer, `metal` and `shinymetal` take a normalized GGX highlight, which brightens as `roughness` falls and dims as it rises; its peak was the same at every roughness
* Direct light under the ray tracer stops where a mesh's interpolated normal turns away from the viewer, so a coarse mesh can show a thin dark band at its outline, as under the path tracer
* Under the ray tracer, point, spot, distant and area light that passes through a `translucent` sheet arrives as a soft glow from the whole sheet, so an object between the sheet and what it lights throws no hard silhouette; `Option "raytracer" "integer gathersamples" [0]` sends the light straight on, as before (#121)
* Under the ray tracer a `translucent` sheet passes on no point, spot or distant light that its own light list leaves off, so a light that shines through the sheet must be on for the sheet too
* A `Surface` request reads the textures it names, so `MakeTexture` and `MakeLatLongEnvironment` must come before the `Surface` that uses their file; a surface declared first warns and reads black, or keeps the file an earlier run left
* `Option "pathtracer" "integer fresnel"` sets nothing and warns once; Fresnel weights every coat
* gman loads a plugin only when it was built for gman's own major and minor version, and refuses any other with an error such as `libmatte.so was built for gman 1.10.0, and this is gman 1.9.0; rebuild the plugin`
* The plugin interface changes, and every shader and renderer plugin rebuilds:
  * `GMANLoadableObjectInfo` takes a plugin's name, author and description as required arguments; a block that leaves one out, or that uses designated initializers, fails to compile
  * `GMANLoadShader` takes `(GMANParameterList const&, gman::TextureResolver const&)`; a shader calls `resolve(name)` once in its constructor for each texture it names, keeps the `std::shared_ptr<gman::Texture const>` and passes that texture, not its name, to `GMANSurfaceEnv::texture` and `environment`
  * One `gman::TextureRegistry` holds a scene's textures: `gman::TextureCache` is gone, `gman::shade`, `albedo`, `bsdf`, `opacity`, `blockerTransmittance`, `shadowWalk` and `GMANRayOccluder` take no cache, and the shader setters of `GMANAttributes` and `GMANOptions` take the registry
  * `gman::BSDF` has no public constructor and no adders; `gman::BSDFBuilder` takes the shading normal, has the same adders and returns the `BSDF` from `build()`, and `gmanshader::addPlasticLobes` takes the builder
  * `gman::BSDF::eval`, `pdf` and `sample` and `gman::BSDFSample` are gone; `bsdf.toward(wo)` returns a `gman::BSDFView`, whose `eval(wi)` includes the cosine and whose `sample(u1, u2)` returns a `weight` in place of `f`
  * `gman::BSDF::withFlatCoats` and `gmanshader::ggxHeadroom` are gone
  * `GMANSurfaceEnv::trace` and `gman::Tracer::trace` take a required `weight`, the factor by which the shader multiplies the colour that comes back; the ray tracer ends a chain of rays by it
  * `gman::PartnerReal` is gone, and `gman::WideReal`, which is `double`, takes its place; `gmanreal.h` no longer includes `<limits>` and `<type_traits>`, and `gmanloadable.h`, `gmanlog.h` and `gmanparallel.h` no longer bring in `ri.h`
  * `GMANColor` and `GMANAlpha` reject an `unsigned char` among three samples, and `GMANByte` and `GMAN_BYTEMAX` are gone; divide each byte by 255

**New**

* `Option "raytracer" "float cutoff" [c]` sets the smallest share of a pixel for which a ray through glass or off a mirror is traced, above 0 and at most 1, 0.005 by default; five stacked panes read 6% dark at the default and within 0.3% at 0.0005, which takes about twice the time
* `Option "raytracer" "integer gathersamples" [n]` sets the directions that gather a `translucent` sheet's glow at each point, 4 by default; more directions mean less grain, and 0 turns the gather off, which takes about a fifth less time in a scene of cloth
* A ray-traced hit on glass or a mirror samples no area light, whose light arrives there along the reflected and refracted rays alone: `samples/materials.rib` takes 12% less CPU time and the teapot project's museum scene 44% less, longer chains of rays included
* The z-buffer clips and rasterizes on every core, and every renderer filters its samples on every core under a built-in `PixelFilter`: on 16 cores a dense mesh at 2400 × 2400 takes 40% less time under the z-buffer and 21% less under the ray tracer
* The path tracer samples the coat of `plastic`, `paintedplastic` and `translucent` in proportion to the light it reflects, so they render with less noise at the same sample count
* `CoordinateSystem` names the current transformation and `CoordSysTransform` places what follows in a named system, in `"camera"` or in `"world"`; a name the scene has not declared stops the file with `RIE_BADTOKEN`
* `GMANSurfaceEnv::transform`, `vtransform` and `ntransform` convert a point, a vector and a normal between `"current"`, `"camera"`, `"world"`, `"object"`, `"shader"` and each space that `CoordinateSystem` names, under every renderer, so a solid texture follows its object (#123)
* `GMANSurfaceShader::definesBSDF()` is false by default, and a shader outside the tree then keeps its look under the ray tracer; a shader whose `bsdf()` is its whole response to every light with a direction returns true, and the ray tracer lights it through that BSDF
* `gman::shadeWithBSDF`, `gman::shadowStart` and `GMANLight::hasDirection()` let a renderer outside the tree light a hit through its BSDF, as the ray tracer does
* `gman::dielectricFresnel` in `gmanbsdf.h` returns the reflectance and the transmitted cosine of a smooth dielectric interface
* The installed headers spell gman's own scalar `gman::Real` and keep `RtFloat` for the RenderMan API; both are `float`, so code that spells `RtFloat` compiles as before
* `<gman/version.h>` defines `GMAN_VERSION`, the version of the installed headers

**Fixed**

* The ray tracer follows a chain of glass and mirror rays until its share of the pixel falls below `cutoff`, where it stopped after four rays: three stacked panes no longer render black, and the thin edge of a glass slab shows what lies behind it
* A ray-traced highlight fades out toward the terminator, where it ended in a hard edge (#120)
* The z-buffer reads each surface at its sample centres: a silhouette draws at its true size, where it was too large, and a partly opaque mesh shows no specks (#36)
* The z-buffer draws a surface that the frame edge cuts once at every sample, and a surface that ends left of or above a crop window no longer paints the crop's first column or row
* The z-buffer renders a scene with no `Clipping` request as it does one whose range encloses the scene: a near surface hides a far one, and a flat surface facing the camera no longer vanishes (#144)
* `Option "pathtracer" "string denoise" ["atrous"]` keeps a surface's colour at its silhouette, where it left a grey rim against an empty background
* The tracers hold one copy of each texture, not one per core: a render with one 2048 × 2048 texture peaks at 110 MB on 16 cores, down from 1.7 GB
* `GMANColor` and `GMANAlpha` build from three `double`s or three `int`s, which did not compile
* `gmanface.h`, `gmansurface.h` and `gmanobject.h` drop `intersects`, which never found a hit, and `gmansurface.h` drops `getUnsentFlux`, which always threw

1.8.1 (2026-12-19)

**Incremental.** The ray tracer and z-buffer drop highlights from lights behind a surface, and each display mode writes its own channels.

**New**

* `gman::displayChannels` in `gmanoutput.h` names the samples a display mode writes, for a driver built outside the tree

**Fixed**

* `plastic`, `metal`, `shinymetal`, `paintedplastic` and the highlight of `translucent` add no highlight from a light behind the surface under the ray tracer, area lights included, and the z-buffer; `specular()` is inline in an installed header, so a shader built outside the tree takes the fix when rebuilt (#114)
* A `Display` mode of `z`, `az` or `rgbaz` stops the frame at `WorldBegin` with `RIE_UNIMPLEMENT`, before it renders or opens a file, instead of writing an RGBA file in place of depth
* A `Display` mode of `a` writes one coverage sample to TIFF, JPEG and PNM, as it does to PNG and OpenEXR, instead of colour
* An `rgba` frame written to PNM, which stores no alpha, warns once that the alpha is dropped, as JPEG does
* `gmanslapi.h` no longer declares `GMANMin`, `GMANMax`, `GMANClamp` and `GMANMix` overloads for colours, points and vectors that had no definition, and drops the uncalled `GMANStep` and `GMANFilterStep`; `gmanmath.h` drops the uncalled `GMANDegrees`, `GMANInversesqrt`, `GMANLogFn`, `GMANSign` and `GMANMix`

1.8.0 (2026-12-18)

**Breaking.** Rebuild every plugin and program that links gman, replace `arealightsamples` with `lightsamples`, and expect path-traced scenes that switch lights off, radiosity scenes whose `Ka` differs from `Kd`, and coated `plastic`, `paintedplastic` and `translucent` surfaces to render differently; gman now builds and ships for Windows.

**Breaking changes**

* The binary interface changes: `GMANHit` and `gman::SurfacePoint` carry a primitive's own `Cs` and `Os`, and `GMANSurfaceEnv` gains `indirectDiffuse()`; rebuild every shader and renderer plugin
* `Option "raytracer" "integer arealightsamples"` sets nothing and warns once, naming its replacement; `Option "raytracer" "integer lightsamples"` sets the shadow rays for every area and dome light, 4 and 16 by default
* The path tracer lights a surface only with the lights its light list leaves on, so `Illuminate` and attribute-scoped lights render as they do under the ray tracer
* Radiosity's bounce light reflects through `Kd`, not `Ka`: a `Kd 0` surface no longer glows, `Ka` no longer scales the bounce, and `metal` and `shinymetal` show none
* `plastic`, `paintedplastic` and `translucent` carry a clear coat weighted by dielectric Fresnel under the path tracer, scaled by `Ks`; `Option "pathtracer" "integer fresnel" [0]` flattens every coat as before

**New**

* gman builds, tests and installs natively on Windows with MSVC or clang-cl through the `windows` and `windows-clang-cl` presets, and each release attaches a Windows x86-64 zip; plugins load as `<name>.dll` beside `gman.exe`
* `LightSource "domelight"` lights the scene with a uniform sky of `intensity` and `lightcolor`, shadowed under the ray tracer, radiosity and the path tracer
* The `translucent` surface shader transmits diffuse light through a thin surface, with `plastic`'s highlight; the ray tracer's shadow rays and radiosity pass light through it, and a clamped coefficient warns
* `Display "integer compressionlevel" [n]` sets a PNG's zlib level, 0 to 9; a value out of range warns and the frame is written at the default, 6
* A `Polygon`, `GeneralPolygon`, `PointsPolygons` or `PointsGeneralPolygons` shades with its own constant, uniform, varying or vertex `"Cs"` and `"Os"` under every renderer; quadrics and patches still take the attribute's (#37)
* Command-line options match case-insensitively on Windows

**Fixed**

* A polygon mesh shows no dark specks or bright streaks along its seams: a ray crossing an edge two faces share hits exactly one of them at any distance, and a polygon's edge is exact, so a ray 1e-5 past it misses (#106)
* A shadow ray leaves a smooth-shaded surface from its true point except near the shadow terminator, so dense meshes no longer self-shadow in streaks under the path tracer or specks under the ray tracer (#106)
* An area light under the ray tracer renders without contour rings or grain, and the path tracer no longer renders it too dark (#96)
* PNG files are written at zlib level 6, not 9: a large frame writes about 15× faster and its file is about 10% larger, with identical pixels
* A stray string between RIB requests raises `RIE_SYNTAX` instead of being dropped (#102)
* RIB names fold to lower case the same way whatever the host's locale
* A TIFF write that fails when the file closes is reported; rendered images no longer claim a copyright; a NaN quantized sample clamps to the request's minimum
* A degenerate `Skew` axis is refused instead of yielding the identity, and a `Rotate` axis is normalized once
* `translucent` adds no highlight when `Ks` is 0
* Output files open in binary mode and stdout and stderr write LF line ends on Windows

1.7.3 (2026-12-07)

**Breaking.** Rebuild every plugin and program that links gman, and port code that changes a colour or an `HPoint` in place or projects through a `Vector4`; the Linux x86-64 tarball runs on Ubuntu 24.04.

**Breaking changes**

* The binary interface changes: `GMANTokenEntry` stores its class and type in one byte each and drops its inline flag; rebuild every shader and renderer plugin
* `GMANColor` and `GMANAlpha` are immutable values: `setRed`, `setGreen`, `setBlue`, `scale`, `+=`, `-=` and `/=` are deleted and `maxSampleValue` is gone; build a new colour with `+`, `-`, `*` and `/`
* `gman::HPoint` is an immutable value: `+=`, `*=` and `*=(Matrix4)` are deleted, and `wToOne()` is const and returns the point with w of 1
* `gman::Vector4::projTransform` is static and returns the projection, and `perspective()` returns the divided `Point`; the overloads that wrote through a reference are gone

**New**

* `GMANColor` and `GMANAlpha` add, subtract and multiply two values of one type, and multiply or divide by a scalar, each returning a new value; adding a colour to an alpha fails to compile

**Fixed**

* The `linux-x86_64` tarball runs on glibc 2.39, Ubuntu 24.04, as `linux-arm64` already did; 1.7.2's needed glibc 2.43
* Declaring a name again as an earlier declaration binds the name to that declaration; it kept resolving to the most recent different one
* `HPoint`'s `+` and `*` act on all four components; they divided by w and then changed only w
* A `Point` built from an `HPoint` divides by w whether or not the `HPoint` is const, and leaves the `HPoint` unchanged
* A gman built without dynamic loading fails a plugin load with one `RIE_SYSTEM` error naming the plugin and the missing loader, where each caller blamed the plugin

1.7.2 (2026-12-06)

**Incremental.** Portrait frames render at their full height in every renderer, and a radiosity solve under `--progress` reports each phase and a time left you can plan by.

**New**

* `--progress` logs each radiosity setup phase (meshing, reflectance, direct light, node averages) and a shooting line at least once a minute
* The radiosity time left comes from the shots still to fire, predicted from a fit of the unshot power; until a fit exists the line says `estimating time left`
* `-d` logs one `Radiosity: trace:` line per shot with its side, share of the unshot power, unshot fraction and seconds

**Fixed**

* A portrait `Format`, taller than wide, renders at its full height; 1.7.1 squashed a 400 × 500 frame into 400 × 320 rows
* A raster side computed from `FrameAspectRatio` rounds to the nearest pixel instead of truncating
* `FrameAspectRatio` of zero or below warns and is ignored, as a non-finite ratio already was

1.7.1 (2026-12-04)

**Incremental.** The macOS arm64 tarball that the 1.7.0 release build could not publish ships; gman itself is unchanged from 1.7.0.

**Fixed**

* The release publishes `gman-1.7.1-macos-arm64.tar.gz` beside the two Linux tarballs; 1.7.0 shipped for Linux only

1.7.0 (2026-12-04)

**Breaking.** Rebuild every plugin and program that links gman, and port code that builds a world, multiplies a point or vector by a matrix, or makes a bounding box; path-traced scenes lit by an `ambientlight` render as the ray tracer renders them.

**Breaking changes**

* The binary interface changes: `GMANError` carries a RIB location and grows from 32 to 64 bytes, and `LOGLVL_VERBOSE` sits between `LOGLVL_DEBUG` and `LOGLVL_INFO`, renumbering `GMANLogLevel`; rebuild every shader and renderer plugin
* `GMANWorld` is a frozen world with no `add`, `freeze` or `frozen()`; `gman::WorldBuilder` builds one, and `GMANWorld::clone()` returns a builder of deep clones
* A point or a vector times a `Matrix4` follows the row-vector convention the CTM uses; a vector ignores the matrix's translation, and a normal times a `Matrix4` no longer compiles
* `GMANBBox` is an immutable value, the `RtFloat` instance of `gman::BBox<T>`: it has no default constructor (`GMANBBox::unbounded()` builds the unbounded box) and no conversion to a mutable `RtBound&`, and `unionWith`, `centroid`, `surfaceArea`, `magnitude` and `padded` are its members
* A primitive receives its box once, through `GMANPrimitive`'s protected constructor, which stores the exact box rounded outward by one float step; `getMagnitude()` returns the box's largest absolute coordinate
* The path tracer renders an `ambientlight` as the shader's ambient term, as the z-buffer, the ray tracer and the radiosity pass do, at the camera hit and along mirror and glass chains; the ambient dome and `Option "pathtracer" "string ambient"` are gone, and a scene that still sets the option gets one warning

**New**

* `--radiosity`, or `GMAN_RADIOSITY` set to any non-empty value, turns on the radiosity pass and selects `gmanraytracer` when `-r` names no renderer; with any other renderer it is a usage error
* `--progress` prints progress lines from every renderer, the z-buffer included, and from the radiosity solve
* Every render logs its renderer and whether radiosity is on, and `-v`, `--verbose` adds the world's primitive count and the sampling settings
* An error while parsing a RIB names its file and line, the innermost archive's: `statue.rib:4: ERROR: RIE_BADFILE -- Expecting float token`
* `samples/greycard/` holds six exposure standards, each patch's 8-bit value given in closed form

**Fixed**

* A tilted, scaled disk or mesh area light no longer lights a receiver in its own plane, and a mesh light no longer lights a receiver just behind a face
* A C API request reports an exception through the error handler instead of letting it reach the caller: `std::bad_alloc` as `RIE_NOMEM`, naming the request, and `RiTransformPoints` returns NULL on failure
* `RiErrorPrint` and `RiErrorAbort` write through the gman log, honouring its level and output settings, where they printed to standard output
* `RiWorldEnd` leaves the world block when its render or save fails, so a later primitive is ignored rather than joining a stale world
* A PNG write that libpng aborts no longer leaks its info struct
* `RiIlluminate` and `RiTransformEnd` name themselves in their error reports

1.6.0 (2026-12-03)

**Breaking.** Rebuild every plugin and program that links gman and port code that changes geometry values in place or walks a raster object's bodies; path-traced scenes lit by an `ambientlight` render brighter, and z-buffer scenes with partly opaque surfaces composite as the ray tracer does.

**Breaking changes**

* The binary interface changes: `GMANOptions`, `GMANAttributes`, `GMANColorSamples`, `GMANTrimCurve` and `GMANSampleBuffer` change layout, and the geometry value types no longer export their destructors and copy assignments
* The geometry types are values: `setX`, `setY`, `setZ`, `setW`, the compound assignments and `operator*=(Matrix4)` are gone; `withX`, `withY`, `withZ` and `withW` return a changed copy, and `p * m` transforms a point
* `Vector::normalize()`, `Vector::magnitude()` and their `Vector4` forms are gone; `gman::normalized(v)` returns a `std::optional` of `v`'s type, empty for a zero or non-finite vector, and `gman::magnitude(v)` returns its length
* `GMANPrimitive` gains a pure virtual `clone() const` that every primitive outside gman must implement, and `GMANObject::clone()` returns a `gman::Owned<GMANPrimitive>`
* `GMANObject` owns its bodies and vertices: `bodies()` and `vertices()` replace `getBody`, `setBody`, `getVert` and `setVert`, and `addBody` and `addVertex` take a `gman::Owned`
* `gman::emitters` reports the ambient lights it skips as a `std::vector<GMANLight const*>*` where it took a `std::size_t*` count
* The path tracer lights a path that escapes after its first bounce with the scene's `ambientlight`s as a uniform dome; `Option "pathtracer" "string ambient" ["none"]` restores the old picture
* Under the z-buffer, a surface with `Opacity` below 1 composites over the surface behind it, where it erased it

**New**

* `GMANWorld::clone()` returns an open copy of a world, cloning each primitive in order
* `Display "x.ppm"` selects the PNM driver

**Fixed**

* A paraboloid draws the radius RenderMan defines in every renderer; one with `zmin` above 0 or `zmax` other than 1 was too narrow
* A transparent z-buffer polygon shows no doubled samples or holes along the edges it shares with its neighbours
* Under the z-buffer, a full sweep's closing seam and a periodic mesh's closing row and column meet without cracks
* A periodic `PatchMesh` whose sub-patches never join, such as one in the power basis, draws once, where the z-buffer drew 15 of its 16 strips twice and lost the last
* A hyperboloid with an end on the z axis has the cone's normal there, where it was zero
* A composited layer clamps each opacity channel to [0, 1]
* A stray number between RIB requests raises `RIE_SYNTAX`, where it was logged only at debug level
* A copied `Blobby` or `SubdivisionMesh` owns its arrays, so copies no longer share them across threads
* `environment` and `specular` return black for a direction that is zero or non-finite, and `paintedplastic` keeps the surface normal for a normal-map texel of exactly 0.5
* A default-constructed `Vector4` has a `w` of 0
* Five warnings and errors say what gman did, such as "request skipped"
* A PNG write that libpng aborts no longer leaks its image and row buffers
* A z-buffer polygon that a crop window cuts at the top no longer indexes outside the edge list

1.5.0 (2026-11-30)

**Breaking.** Rebuild every plugin and program that links gman and port code that uses the geometry, matrix or world types to their new forms; existing scenes render as before apart from a few pixels the fixes below move.

**Breaking changes**

* The binary interface changes throughout the geometry, matrix and world headers
* `GMANVector`, `GMANPoint`, `GMANVector4` and the other geometry types are aliases of templates on their scalar, such as `gman::Vector<RtFloat>`, with named coordinate members; their less-than operators are gone
* `GMANMatrix4` is an immutable value derived from `gman::Matrix<T, N>`: `identity`, `concat`, `assign`, `persp`, `trans`, `rot`, `scale`, `skew`, `prjPersp`, `prjOrtho`, `setBasis`, the in-place `invert` and the non-const `operator[]` are deleted; free functions such as `gman::trans` and `gman::rot` build a matrix, and `operator*` composes two
* `gman::Matrix::inverted()` returns `std::optional`, empty for a singular or non-finite matrix; the viewing transform and parametric patches still raise `RIE_MATH` "Cannot invert matrix"
* `gman::InvertibleMatrix::determinant()` returns `gman::WideReal`
* `GMANWorld` replaces `GMANWorldManager` and `GMANLinearWorldManager`; a renderer receives the frozen world as `render()`'s first parameter and iterates it with `ofType<T>()`
* `GMANObjectManager` is `GMANPrimitiveFactory` and `GMANRayInterface` is `GMANRayPrimitive`; a factory returns a `gman::Owned` primitive, empty for a request that builds nothing, and takes its options, attributes and transform by const reference
* `GMANLightSourceMgr` owns its lights as `gman::Owned<GMANLight>`

**New**

* `--bit-depth 8|16` sets the sample depth of TIFF, PNG and PNM output when the RIB sets no `Quantize "rgba"`
* PNG and PNM write 16-bit samples when `Quantize` max exceeds 255, up to 65535
* `Option "statistics" "integer progress" [1]` logs one progress line per whole percent of rows under the ray and path tracers, with elapsed and remaining time
* The ray and path tracers warn once per world when they drop a `NuPatch`

**Fixed**

* Each `WorldBegin` starts an empty world, and a primitive outside a world block is ignored; a multi-file run no longer carries one frame's geometry into the next
* A request that builds no geometry adds nothing to the world
* Matrices invert by LU decomposition with partial pivoting: nearly singular placements invert accurately where the cofactor form failed, and a few pixels move by at most 8/255
* A matrix with an infinite entry has an infinite or NaN determinant, never a finite one
* Normalizing a vector shorter than 1e-10 gives a unit vector, and vector length no longer underflows or overflows at extreme scale
* An environment lookup with a direction shorter than 1e-10 returns the colour that direction names
* A mesh area light with a tiny edge or a thin face stays lit for a far receiver, and a receiver on a face's edge gets the correct solid angle
* A negative parameter count raises `RIE_RANGE` where the parameter list allocates

1.4.0 (2026-11-26)

**Breaking.** Rebuild every plugin and program that links gman, switch to the renamed CMake targets and check scripts against the new command line; ray-traced scenes with area lights, glass or opacity-mapped cutouts render differently.

**Breaking changes**

* The binary interface changes: `GMANOptions` gains `isColorQuantizeSet`, `gman::Lobe` gains `transmitWeight` and `GMANRayOccluder`'s constructor takes a `TextureCache&`
* The core library is `libgman`, CMake target `gman::gman`, where it was `libgman_core`; the executable's CMake target is `gman_cli`, and the program is still `gman`
* A usage error prints on stderr and exits with CLI11's status, such as 109 for an unknown flag, where 1.3 exited 1
* A flag after a file applies, so `gman scene.rib -q` renders quietly; `--` ends the options
* A run needs a file, so `gman -d` alone is a usage error
* `GMANQuadraticRoots` is gone from `gmanmath.h`
* Under the ray tracer, a shadow passes through glass and opacity-mapped cutouts, where glass and a cutout card cast a solid shadow
* The ray tracer lights from area lights; `Option "raytracer" "integer arealightsamples"` sets the draws per light (default 4), and area-lit scenes render slower

**New**

* Every flag has a long name, and help prints on stdout and exits 0
* `AreaLightSource` on `Polygon`, `GeneralPolygon`, `PointsPolygons` and `PointsGeneralPolygons` emits under both tracers, one-sided along the winding's normal; patch emitters work but are slow
* The ray tracer renders `Patch` and `PatchMesh`
* `glass` reads `eta`, `Kr` and `Kt`, defaulting to BMRT's 1.5, 1 and 1; `eta` and `Kt` need an inline declaration, as in `"float eta" [1.33]`
* `gman::BSDF` adds `addDielectric(reflectWeight, transmitWeight, eta)`
* `Option "pathtracer" "string denoise" ["atrous"]` denoises a path-traced image with an edge-avoiding à-trous filter
* A build with `GMAN_WITH_EXR` writes linear float OpenEXR. gman still reads sRGB textures and colours as linear, so EXR output looks washed out in a colour-managed viewer until colour management lands (#12)
* The release tarball's binaries are stripped: `gman` is 412 kB, down from 519 kB

**Fixed**

* A surface near an area light collects no white specks under either tracer
* Under the ray tracer, a partly opaque surface seen through glass or in a mirror composites as it does in direct view
* A texture on a periodic mesh keeps its direction across the seam
* A non-finite request value, such as a `Format` aspect, `FrameAspectRatio`, `PixelFilter` width or `Exposure`, is ignored
* A NaN shader colour reads as 0 and a NaN coverage as opaque
* `noise` and texture lookups return NaN for a non-finite coordinate
* An area emitter with a singular placement contributes nothing
* The C API frees a render context whose `RiBegin` fails

1.3.1 (2026-11-24)

**Incremental.** The macOS arm64 tarball 1.3.0 lacked ships, and no library code changes.

1.3.0 (2026-11-24)

**Breaking.** Rebuild every plugin and program that links gman. PNG alpha changes meaning, and malformed files that rendered before now stop.

**Breaking changes**

* The binary interface changes; `SameMinorVersion` refuses 1.3 to a consumer asking for 1.2
* PNG writes straight alpha, so a tool that divides gman PNG colour by alpha must stop; TIFF stays premultiplied
* The RIB parser stops the file on an array that is short, mistyped or at odds with its count
* A `Quantize` the output driver cannot store stops the file
* Imagers run, so a scene's `Imager` request, ignored before, changes its image
* `GMANMAX`, `GMANMIN` and `PI` are gone, and `GMANMin`, `GMANMax` and `GMANClamp` drop a NaN operand

**New**

* The ray tracer and the radiosity pass run on every core, and the BVH builds by binned surface area: the vase ray-traces 9× faster than in 1.2.0 and the bike scene 23× faster
* gman ships the standard `background` imager
* `paintedplastic` takes an opacity map and a tangent-space normal map
* `PixelVariance` stops a path-traced pixel early without biasing it
* RIB `ColorSamples` sets the colour sample count, and `Color` and `Opacity` read at it
* `gmanshaderparams.h` installs, so a shader reads its declared parameters by name
* Ray-traced shading points carry `dPdu` and `dPdv`
* The release preset links with LTO

**Fixed**

* A request issued out of mode warns and is ignored, and the file renders on
* A shader that fails to load reports `<Request> "<name>" failed to load: <reason>` and stops the file
* A missing texture warns once per world instead of once per worker
* A polygon's per-vertex `"N"` shades smoothly under all three renderers, and its shadows lose the dark wedges along triangle edges
* Shading splines evaluate the basis they name
* The ray kernel returns no NaN

1.2.0 (2026-11-17)

**Breaking.** Relink any program or plugin that uses ray or raster code, and rebuild any that touches `GMANViewingSystem` or `GMANOptions`. Images are unchanged.

**Breaking changes**

* gman splits into three shared libraries. `libgman_core` keeps the RenderMan interface, its state and the shared contracts; the ray geometry, BVH, occluder, emitters and indirect-light pass move to `libgman_ray`, and the z-buffer's raster sources to `libgman_raster`. A consumer that uses a moved symbol links `gman::gman_ray` or `gman::gman_raster`, and `SameMinorVersion` refuses 1.2 to a consumer asking for 1.1
* `gmanribparse.h`, `gmanribtokenize.h`, `gmanrendermanimpl.h` and `gmangraphicstate.h` stop installing; `GMANRIBParse` and `GMANRenderManImpl` stay exported
* `GMANViewingSystem::cameraRay`, `ray`, `rasterToScreen` and `screenToRaster` are `const`, so an override of `cameraRay` adds `const`
* `GMANViewingSystem::visible(GMANFace)` gives way to the pure virtual `facesCamera(GMANPoint const&, GMANVector const&) const`, and `gman::faceVisible` in `gmanface.h` applies `Sides` and `Orientation`
* `GMANOptions` gains a trailing member, so code that constructs, copies or embeds one rebuilds

**New**

* The path tracer renders on every core, and an image is byte-identical at any worker count
* Ray headers export through `GMANRAY_EXPORT` from `<gman/rayexport.h>`, and raster headers through `GMANRASTER_EXPORT`
* `gmanparallel.h` installs `gman::parallelFor` and `gman::parallelWorkers`, which a renderer plugin shards its work through
* `gmanviewingsysteminputs.h` installs, and `gman::makeViewingSystem` builds the viewing system from `gman::resolveViewingSystemInputs`
* `GMANOptions::getNamedOption` reads any `Option` parameter the typed handlers do not, by option and parameter name, so a renderer reads its own options without a new handler
* Every installed library and plugin carries the install run path, so a plugin finds the library it names
* `samples/vase.rib` renders at 1280 by 800 with a 16-bit tiled floor and water from `samples/vasewater.rib`, and `samples/materials-pathtraced.png` is a 2048-path render

**Fixed**

* A parameter whose value contradicts its declaration is dropped with one error naming the request and the token, and the file renders on; `Option "user" "string mode" [1]` crashed the renderer, a short array was over-read and a large declared count overflowed. A mixed array, or a float literal for a declared integer, still stops the file

1.1.0 (2026-11-16)

**Breaking.** Rebuild an output driver built outside the tree; a scene renders differently only where it reads a 16-bit texture or asks TIFF for float samples.

**Breaking changes**

* `GMANOutput` gains `writesFloat()` and `writeFloatImage(DisplayMode, std::vector<float> const&, RtFloat)`, moving its vtable; `SameMinorVersion` refuses 1.1 to a consumer asking for 1.0
* `gmansegment.h` and `GMANSegment` are gone, and `gmantypes.h` stops declaring `GMANFace`, `GMANSurface`, `GMANFacePtr`, `GMANSurfacePtr`, `GMANFaceList` and `GMANSurfaceList`
* `Quantize "rgba" 0 0 0 0` with a TIFF `Display` writes 32-bit float samples after gain and gamma, unclamped, so radiance above 1 reaches the file, where it wrote 8 bits with a warning; other drivers keep that fallback

**New**

* `MakeTexture` and `MakeLatLongEnvironment` write a 16-bit texture from a 16-bit picture

**Fixed**

* A 16-bit TIFF texture samples at 16-bit precision. A 16-bit layout read only at 8 bits, such as a tiled or bottom-up one, renders and warns, naming the file

1.0.2 (2026-10-18)

**Incremental.** Shared polygon edges and quadric rims render without seams under the ray tracer and the radiosity pass.

**Fixed**

* A ray landing on an edge two polygons share hits, so the ray tracer leaves no transparent hairline there and the radiosity pass closes its corner seams
* The radiosity pass leaves no black arc on a quadric's rim. It now chooses an element's side from the hit's normal, so a quadric shades differently over its whole body: a torus the old pass painted flat grey shades like a cylinder

1.0.1 (2026-10-09)

**Incremental.** The z-buffer draws no spikes at the frame edge.

**New**

* `samples/materials.rib` sets gold, glass and mirror balls and a plastic torus before a clay wall under two area lights; `samples/materials-pathtraced.png` is its render, and the release tarball carries the scene

**Fixed**

* A polygon leaving the frame blends its clipped vertex's colour and alpha along the edge, so the z-buffer draws no spikes at the frame edge

1.0.0 (2026-09-29)

**Breaking.** Rebuild every shader, renderer and output-driver plugin. `gman` stops a file at its first error, and output changes in every format.

**Breaking changes**

* The plugin binary interface changes, and every shader, renderer and output-driver plugin rebuilds:
  * `GMANLoadShader` takes `GMANParameterList const&` and builds one shader instance per `Surface` call, and `GMANDestroyShader(GMANShader*)` is required; both are `extern "C" GMAN_EXPORT` in `gmanshader.h`
  * `computeCi` and `computeOi` are `const` and return colour by value, so a shader drops mutable state and function-local statics
  * `GMANSurfaceShader` gains the virtuals `bsdf` and `albedo`; a `bsdf` override must not call the base `albedo`, since the two would recurse
  * `GMANShader::set` and the protected `pl` and `renderer` members are gone, and `GMANLoadableShader` takes `(char const*, GMANParameterList const&)` and is neither copyable nor movable
  * The `GMANAttributes` shader setters and `GMANOptions::setImager` lose their `GMANRenderer&` parameter, `getSurface` returns `std::shared_ptr<GMANSurfaceShader const>`, `getSurfaceParameters` is gone and `GMANOptions::imagerModule` is a `std::shared_ptr<GMANLoadableShader>`
  * `GMANSurfaceEnv` gains its texture cache and a trailing `indirect` colour, which `ambient()` adds, and `gman::shade` takes `TextureCache*` and `GMANColor const* indirect`
  * `GMANObjectManager`'s four polygon virtuals give way to the pure virtual `getRSPolygonMesh` over `GMANPolygonMesh`
  * `GMANQuantize` is an aggregate of `one`, `min`, `max` and `ditheramplitude`
  * An output driver's `writeImage` receives packed samples and their bit depth, and `GMANColorRGB` is gone
  * The column-vector `GMANPoint::operator*(GMANMatrix4 const&)` and `GMANVector::operator*(GMANMatrix4 const&)` are gone; `gman::transformPoint` and `gman::transformDirection` are the row-vector forms
  * `gmanslapi.h` drops `distance`, `ptlined` and `rotate`, which had no definition
* `gman` stops a file at any error reported at `RIE_ERROR` or above: no image, exit status 1 and the run moves to the next file. A scene naming an undeclared token, such as `Surface "plastic" "Kdd" [0.2]`, rendered and exited 0 in 0.9.1. A stop inside `WorldBegin` makes every later file on the command line fail with `RIE_ILLSTATE`. An embedder keeps `RiErrorPrint` as its default handler and sees no change
* A `Surface` that fails to load reports `RIE_NOSHADER` at `RIE_ERROR`, names the request and binds the default surface
* Through the C API, `RiDisplacement`, `RiAtmosphere`, `RiInterior`, `RiExterior` and `RiImager` map a token to `lib<name>.so` as `Surface` does, so a caller that passed `"libmatte.so"` now fails; a failed load reports `RIE_NOSHADER` and leaves that shader unset
* `gman -r gmanradiosity` is gone; radiosity is a pass of the ray tracer, loaded as `libradiosity.so`
* `gman` rejects an unrecognized flag: `gman -x scene.rib` prints the usage text and exits 1
* Every output driver rounds and dithers by `Quantize`, so most existing renders change
* The framebuffer keeps unclamped colour until output, so `Exposure` gain past 1 clamps a channel to 255 where it wrapped, and a NaN writes 0
* A PNG honours its `DisplayMode`: `"rgb"` writes no alpha, `"a"` writes grey coverage and the other modes write premultiplied colour with real coverage alpha. PNG carries no `gAMA` chunk, so viewers show its bytes as written
* `noise()`, `pnoise()` and `cellnoise()` draw from their own seeded `std::mt19937`, so their values change and now agree across platforms, and the process's `rand()` sequence is left alone
* `build.sh` is gone; the `dev` preset and the devcontainer carry the same toolchain

**New**

* Path tracing: `gman -r gmanpathtracer scene.rib` traces unidirectional paths with next-event estimation and Russian roulette, and `Option "pathtracer" "integer samples" [n]` sets the paths per pixel
* Area lights: `AreaLightSource "arealight"` turns the `Sphere` or `Disk` after it into a one-sided emitter of `intensity` × `lightcolor`, which the path tracer samples with multiple importance sampling
* Bounce light under the ray tracer: `Option "render" "string indirect" ["radiosity"]` runs a radiosity pass, and `Option "radiosity" "float elementsize"` sets its patch size
* Every built-in shader returns a BSDF the path tracer samples: GGX beside diffuse for `plastic`, `paintedplastic`, `metal` and `shinymetal`, and exact-Fresnel delta lobes for `mirror` and `glass`
* A TIFF `Display` writes 16 bits a sample once `Quantize`'s `max` exceeds 255
* `gmansampling.h` installs a counter-based sampler with stratified patterns and the warps the path tracer draws with, and `Sphere` and `Disk` sample their own surface by area
* `gmantexture.h` installs `gman::TextureCache`; `gman::IndirectPass`, `gman::loadIndirectPass`, `gman::hitSurfacePoint`, `gman::albedo` and `gman::resolveLoadableShader` are exported
* A release tarball installs itself: `sudo ./install.sh`, with `--prefix DIR` and `--uninstall`

**Fixed**

* The C API's 38 variadic entry points walk their `va_list` once; on x86-64 they read past the caller's arguments
* The PNM, PNG and JPEG drivers raise `RIE_SYSTEM` on a failed write instead of exiting 0 with a truncated file, as does a failed TIFF scanline, though a full disk on a single-strip TIFF still exits 0; JPEG warns when its display mode asks for alpha or depth it cannot carry
* `RiPolygon` warns on a negative or overflowing `nverts` and adds nothing, where it aborted
* A RIB primitive parameter longer than its declared length warns before truncating
* `GMANMatrix4`'s scalar multiply scales all sixteen entries, so a moving transform interpolates correctly
* RIB `Points` passes its point count to `RiPointsV`; `Points` still draws nothing
* A RIB byte at or above 0x80 classifies correctly, and a primitive request that throws frees its transform

0.9.1 (2026-09-24)

**Incremental.** The ray tracer draws every polygon request, and the ray tracing headers install for plugins.

**New**

* The ray tracer draws `GeneralPolygon`, `PointsPolygons` and `PointsGeneralPolygons`, holes included
* The ray primitives, `GMANRayObjectManager`, `GMANRayBVH` and `GMANRayOccluder` install their headers, so a plugin can trace with them

**Fixed**

* The z-buffer dices a polygon by its size on screen: 10,000 small quads at 1600×900 render in 0.61 s and 288 MB, down from 3.53 s and 904 MB
* A redeclared `fov` takes effect

0.9.0 (2026-09-23)

**Breaking.** Rebuild every plugin and shader; existing scenes render differently.

**Breaking changes**

* The plugin binary interface changes, and every plugin and shader rebuilds. `gman::shade` takes a trailing `gman::Tracer const*`; `gman::Occluder::transmission` and `gman::Tracer::trace` take a trailing `RtFloat surfaceMagnitude`, which an implementation adds; `GMANSurfaceEnv`, `gman::SurfacePoint`, `GMANSampleBuffer`, `GMANOutVertex` and `GMANBitmap` change layout
* The default background is black, per the RISpec, where an uncovered pixel was white
* A TIFF `"rgba"` `Display` writes premultiplied coverage alpha, and `"rgb"` writes three samples
* A world block with no `Display`, or with a `"framebuffer"` one, raises `RIE_ILLSTATE` at `RiWorldEnd`
* The z-buffer dices a polygon before shading, so a texture reads correctly and a highlight resolves across the face, at about 31× the time and 21× the memory of 0.8.3 on 10,000 quads

**New**

* `mirror` and `glass` reflect and refract through the new `trace()` shading call under `-r gmanraytracer`; under the z-buffer `trace()` returns black. A shader that calls `trace()` reads every parameter before its first call and writes `Ci` after its last
* The ray tracer draws `Torus`, and a `Hyperboloid` whose two points share a z draws its annulus
* The ray tracer builds a bounding volume hierarchy each frame instead of testing every primitive
* `GMANAttributes`, `GMANWorldManager`, `GMANTorus`, `GMANPoint`, `GMANBBox`, `GMANColorSamples` and the light, volume, displacement and imager shader bases are exported, so a release-built plugin can subclass or copy them

**Fixed**

* A surface named more than once shades with its own `RiSurface` parameters, not the last call's
* `fresnel()` returns physical reflectance and transmittance; it returned NaN at normal incidence and values outside [0, 1] elsewhere
* A ray-traced quadric's hits land within 1e-5 of its surface at any distance
* A textured ray-traced `Polygon` interpolates its `s` and `t`
* `gman` survives a file with no `WorldBegin` after one that rendered, and `RiEnd` after a failed `RiBegin`

0.8.3 (2026-09-22)

**Breaking.** A RIB file with an out-of-range integer, or a float where an integer is declared, now fails, and two installed declarations change.

**Breaking changes**

* A float literal where an integer is declared raises `RIE_SYNTAX`, and an integer outside `RtInt` raises `RIE_RANGE`
* `gmancolor.h`'s `GMANConvert*` functions are gone, and `GMANToken::getLongInt()` is `getInt()`, returning `RtInt`

**New**

* The ray tracer renders, builds by default and installs: `gman -r gmanraytracer scene.rib` traces convex `Polygon` and every quadric but the torus, casts shadow rays and composites `Opacity` up to 16 layers. `-r <name>` loads any renderer plugin
* `gmanshading.h` installs `gman::shade`, `gman::Appearance` and `gman::SurfacePoint`, and `gmanocclude.h` installs `gman::Occluder`, the shading interface a renderer plugin calls

**Fixed**

* A parameter declared `integer` reaches its request as an `RtInt`, where `[4]` arrived as 1082130432
* A RIB string decodes its escapes, so an escaped quote stays in the string
* A short array on `Polygon` or a quadric zero-fills with a warning instead of reading past its allocation
* A `Declare` array size past `RtInt`'s range raises `RIE_RANGE` instead of aborting
* `GMANViewingSystem::cameraRay` honours the field of view

0.8.2 (2026-09-19)

**Breaking.** Rebuild every plugin; a release build exports only tagged symbols.

**Breaking changes**

* A release build exports only what `GMAN_EXPORT` tags, 793 symbols where 0.8.1 exported 1604, so a plugin calling an untagged symbol stops linking
* `RtBoolean` is a fixed `short`, changing the mangled name of every C++ signature that carries one; `RI_NULL` is the pointer-width `(RtToken)0`, which C++ must cast explicitly to a handle type such as `RtLightHandle`; `ri.h` drops `NCOMPS`
* 16 headers stop installing, `gmanparallel.h` among them
* `ri.h` spells `RiIlluminate` and `RiTransformEnd` correctly and drops the misspellings
* `GMANGammaCorrect` and `GMANOutput::setExposure` are gone; `gman::gammaCorrected` in `gmangamma.h` replaces them
* `gman_rib` is gone; `RiBegin` on a name ending `.rib` writes RIB through `libgmanrib.so`
* A textured sphere's texture turns half a turn, and a partial sphere starts its sweep at +x, as the RISpec and the other quadrics do
* Three diagnostics drop a `GMANContext:` or `GMANInlineParse:` prefix

**New**

* gman installs as a CMake package: `find_package(gman CONFIG REQUIRED)` and link `gman::gman_core`
* The tree's shaders live in `namespace gmanshader`, the convention for a new shader plugin

**Fixed**

* The install carries `libshinymetal.so`
* `Exposure` gain and gamma apply before a pixel narrows to a byte, so gamma lifts a channel below 1/255
* A C program that passes a shader a parameter survives its next `RiBegin`/`RiEnd` cycle and its exit

0.8.1 (2026-09-17)

**Incremental.** The release tarballs 0.8.0 lacked ship.

**Fixed**

* All three release tarballs ship; 0.8.0 shipped one

0.8.0 (2026-09-17)

**Breaking.** libtiff and C++20 are required, plugins drop their copyright field, and patches need reformatting.

**Breaking changes**

* libtiff is required, and `GMAN_WITH_TIFF` is gone
* C++20 is the floor: GCC 13 or Clang 17. `gmanguard.h`, `gmanmutex.h` and `gmanthread.h` are gone
* The PNG and JPEG drivers build only where their library is present, and their headers stop installing; a `Display` naming a driver the build lacks fails with `RIE_BADFILE`
* `GMANLoadableObjectInfo` drops its `copyright` field, and `GMANLoadable::getCopyright` and `GMANLog::copyright` are gone
* The tree is formatted with clang-format, so a patch against an earlier tree needs reformatting

**New**

* Texturing: `MakeTexture` makes a texture and `texture(name, s, t)` samples it, honouring `swrap` and `twrap`; polygons carry per-vertex `s` and `t`
* Environment maps: `MakeLatLongEnvironment` makes one, `environment(name, R)` samples it, and the `shinymetal` shader uses it
* `LightSource "spotlight"`, with `coneangle`, `conedeltaangle` and `beamdistribution` in radians as the RISpec specifies
* `GeneralPolygon`, `PointsPolygons` and `PointsGeneralPolygons` render, concave outlines and holes included
* `NuPatch` renders; `TrimCurve` parses and trims nothing yet
* `gman --version` lists the output drivers a build carries

**Fixed**

* `gman -l` stays inside its buffer and sets the log file without deadlocking
* A malformed RIB frees everything it allocated, and a `Declare` whose array size overflows is rejected
* The JPEG driver reports a file it cannot open, where it reported success

0.7.1 (2026-09-08)

**Incremental.** It fixes an out-of-bounds read on malformed RIB; upgrade from 0.6.0 or 0.7.0.

**Fixed**

* A RIB array shorter than its declaration zero-fills with a warning naming the parameter and both lengths, where it read past the parser's buffer: `Patch "bilinear" "P" [-1 -1 0  1 -1 0]` did. A program calling an `Ri*V` entry point directly still owns its array lengths
* A zero basis step in `GMANPatchPolyObjectManager` is rejected instead of dividing by zero

0.7.0 (2026-09-07)

**Breaking.** Every image changes: renders are anti-aliased.

**Breaking changes**

* `PixelSamples` and `PixelFilter` take effect, so every render changes
* Release binaries cover linux-x86_64, linux-arm64 and macos-arm64; Intel macOS builds from source

**New**

* The z-buffer anti-aliases through a per-sample buffer convolved by the pixel filter
* `Patch` renders, bilinear and bicubic
* `PatchMesh` renders, bilinear and bicubic, periodic or not, through the B-spline, Bezier, Catmull-Rom and Hermite bases

**Fixed**

* `RiTriangleFilter` is zero outside its support, and `RiGaussianFilter` applies the RISpec's `2/width` rescale
* `GMANVector4::operator*=(GMANMatrix4 const&)` transforms its point, where it discarded the result

0.6.0 (2026-09-06)

**Breaking.** The first release since 0.1.0 in 2000; CMake replaces Autotools, and the Windows build is gone.

**Breaking changes**

* Autotools and the Windows tree are gone; CMake 3.21 presets build gman with C++17
* `GMANDLL` is `GMAN_EXPORT`

**New**

* The seven RenderMan quadrics and convex `Polygon` render, shaded by `matte`, `plastic` or `metal`, lit by `ambientlight`, `distantlight` and `pointlight`, and written as TIFF, PNG, JPEG or PNM
* The RIB front end covers a working subset of RISpec 3.2: camera and transform setup, lights, surface shaders, array and inline-declared parameters, `facevarying` parameters, gzipped streams and `ReadArchive`. An unsupported request warns once and is skipped
* The CMake presets `dev`, `release` and `debug`, with ASan and UBSan, build it
* The licence is LGPL-2.1-or-later, and the name is "GMAN, a RenderMan-compatible renderer"

**Fixed**

* Array parameters reach the renderer, so `fov [45]` takes effect
* Transforms compose in the right order, so an in-world `Rotate` turns about the world origin
* Perspective clipping honours the screen window, so a wide frame draws edge to edge
* Loading two shaders in one scene works

0.1.0 (2000-02-13)

* First major rewrite, and code restructure
* Improved object oriented model and design

0.0005 (1999-11-15)

* Added GNU Autoconf/Automake support

0.0004 (1999-10-28)

* Added the gman.1 manual page

0.0003 (1999-05-08)

* Added some more code, and improved the zbuffer and base shaders

0.0002 (1999-04-17)

* Added automake/autoconf and rip parse objects

0.0001 (1999-04-10)

* Added support for Points, Vectors, and Matricies and other base environment objects

0.0000 (1999-03-01)

* Started this crazy project
