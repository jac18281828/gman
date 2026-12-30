# RenderMan requests in GMAN

This table lists every request of the RenderMan Interface and says how far gman 1.10.2 carries it out.

- **Parsed.** gman recognizes the request in a RIB file and reads its arguments. "C only" marks a
  function that has no RIB request.
- **Supported.** gman acts on the request; the note gives its limits. "C only" means that the call
  works from a C program and the RIB request does not.

A request named without `Ri` is the C function `Ri` plus that name, and `RiFoo` shares a row with
`RiFooV`.

## Graphics state and blocks

| Request | Parsed | Supported | Note |
| --- | --- | --- | --- |
| RiBegin | C only | Yes | Name picks the renderer; a ".rib" name writes RIB. |
| RiEnd | C only | Yes |  |
| FrameBegin | Yes | Yes |  |
| FrameEnd | Yes | Yes |  |
| WorldBegin | Yes | Yes |  |
| WorldEnd | Yes | Yes |  |
| AttributeBegin | Yes | Yes |  |
| AttributeEnd | Yes | Yes |  |
| TransformBegin | Yes | Yes |  |
| TransformEnd | Yes | Yes |  |

## Options

| Request | Parsed | Supported | Note |
| --- | --- | --- | --- |
| Format | Yes | Yes |  |
| FrameAspectRatio | No | C only | RIB skips it with a warning. |
| ScreenWindow | Yes | Yes |  |
| CropWindow | Yes | Yes |  |
| Projection | Yes | Yes | Any name but "orthographic" renders as perspective. |
| Clipping | Yes | Yes | Z-buffer only; both tracers ignore it. |
| DepthOfField | Yes | No |  |
| Shutter | Yes | No | No motion blur; reaches only an Imager's time and dtime. |
| PixelVariance | Yes | Yes | Path tracer only. |
| PixelSamples | Yes | Yes |  |
| PixelFilter | Yes | Yes |  |
| Exposure | Yes | Yes |  |
| Imager | Yes | Yes | Ships "background"; any other name loads a plugin. |
| Quantize | Yes | Yes | "rgba" only; "z" is stored and unused. |
| Display | Yes | Yes | File output only; depth modes are refused. |
| Hider | Yes | No |  |
| ColorSamples | Yes | No | Three samples only; other counts make Color fail. |
| RelativeDetail | Yes | No |  |
| Option | Yes | Yes | The names in the next table. |

These options have an effect:

| Option | Parameters |
| --- | --- |
| `"render"` | `string indirect` (ray tracer; `"radiosity"` ships) |
| `"radiosity"` | `float elementsize` |
| `"raytracer"` | `integer lightsamples`, `integer gathersamples` and `float cutoff` |
| `"pathtracer"` | `integer samples`, `integer minsamples`, `string denoise`, `integer denoiseiterations`, `float denoisecolor`, `float denoisenormal` and `float denoisealbedo` |
| `"texture"` | `float width` |
| `"statistics"` | `integer progress` |

Write a parameter's type inline, as here, or `Declare` it first; gman drops an undeclared name without
a warning. `"raytracer" "arealightsamples"`, `"pathtracer" "ambient"` and `"pathtracer" "fresnel"`
print a warning and set nothing. gman stores any other option and leaves it unused.

## Attributes

| Request | Parsed | Supported | Note |
| --- | --- | --- | --- |
| Color | Yes | Yes |  |
| Opacity | Yes | Yes |  |
| TextureCoordinates | Yes | Yes | Patches; quadrics in z-buffer; PatchMesh in tracers. |
| Surface | Yes | Yes | Eight shipped, no "constant"; other names load plugins. |
| Atmosphere | Yes | No | Shader never runs; a missing one stops the render. |
| Interior | No | No | C call loads a volume shader that never runs. |
| Exterior | No | No | C call loads a volume shader that never runs. |
| ShadingRate | Yes | Yes | Z-buffer only. |
| ShadingInterpolation | Yes | No |  |
| Matte | Yes | No |  |
| Bound | No | No |  |
| Detail | Yes | No |  |
| DetailRange | Yes | No |  |
| GeometricApproximation | Yes | No |  |
| Orientation | Yes | C only | Z-buffer. In RIB, it has no effect and stops ReverseOrientation. |
| ReverseOrientation | Yes | Yes | Z-buffer only; no effect after any RIB Orientation. |
| Sides | Yes | Yes | Z-buffer only. |
| Displacement | Yes | No | Shader never runs; a missing one stops the render. |
| Attribute | Yes | No | No attribute name has an effect. |

## Lights

| Request | Parsed | Supported | Note |
| --- | --- | --- | --- |
| LightSource | Yes | Yes | ambientlight, distantlight, pointlight, spotlight, domelight; no plugins. |
| AreaLightSource | Yes | Yes | Tracers only; spheres, disks, polygons, patches, subdivisions emit. |
| Illuminate | Yes | Yes |  |

## Transforms

| Request | Parsed | Supported | Note |
| --- | --- | --- | --- |
| Identity | Yes | Yes |  |
| Transform | Yes | Yes |  |
| ConcatTransform | Yes | Yes |  |
| Perspective | No | C only | Its matrix is singular, so later geometry vanishes. |
| Translate | Yes | Yes |  |
| Rotate | Yes | Yes |  |
| Scale | Yes | Yes |  |
| Skew | Yes | C only | A RIB Skew is read and dropped. |
| CoordinateSystem | Yes | Yes |  |
| CoordSysTransform | Yes | Yes |  |
| TransformPoints | C only | No | Returns null. |
| Deformation | No | No |  |

## Geometry

| Request | Parsed | Supported | Note |
| --- | --- | --- | --- |
| Polygon | Yes | Yes |  |
| GeneralPolygon | Yes | Yes |  |
| PointsPolygons | Yes | Yes |  |
| PointsGeneralPolygons | Yes | Yes |  |
| Basis | Yes | Yes |  |
| Patch | Yes | Yes | "P" only; "Pz" and "Pw" draw nothing. |
| PatchMesh | Yes | Yes | "P" only. |
| NuPatch | Yes | Yes | Z-buffer only. |
| TrimCurve | Yes | No |  |
| SubdivisionMesh | Yes | Yes | "catmull-clark" only. |
| Sphere | Yes | Yes |  |
| Cone | Yes | Yes |  |
| Cylinder | Yes | Yes |  |
| Hyperboloid | Yes | Yes |  |
| Paraboloid | Yes | Yes |  |
| Disk | Yes | Yes |  |
| Torus | Yes | Yes |  |
| Points | Yes | No | Draws nothing, without a warning. |
| Curves | Yes | No | Draws nothing, without a warning. |
| Blobby | Yes | No | Draws nothing, without a warning. |
| Procedural | Yes | No |  |
| Geometry | No | No |  |

## Solids and objects

| Request | Parsed | Supported | Note |
| --- | --- | --- | --- |
| SolidBegin | Yes | No | No CSG; every solid draws as plain surfaces. |
| SolidEnd | Yes | No |  |
| ObjectBegin | Yes | No | Its geometry draws where defined, only inside the world. |
| ObjectEnd | Yes | No |  |
| ObjectInstance | Yes | No | Draws nothing. |

## Motion

| Request | Parsed | Supported | Note |
| --- | --- | --- | --- |
| MotionBegin | Yes | No | No blur: first transform, last attribute, all geometry. |
| MotionEnd | Yes | No |  |

## External resources

| Request | Parsed | Supported | Note |
| --- | --- | --- | --- |
| MakeTexture | Yes | Yes | TIFF input only; filter and widths ignored. |
| MakeBump | Yes | No |  |
| MakeLatLongEnvironment | Yes | Yes | TIFF input; shinymetal ignores the map under the path tracer. |
| MakeCubeFaceEnvironment | Yes | No |  |
| MakeShadow | Yes | No |  |
| ArchiveRecord | Yes | No | No C definition: a C program fails to link. |
| ReadArchive | Yes | Yes | RIB only: RiReadArchive is declared but never defined. |

## C API utilities

| Request | Parsed | Supported | Note |
| --- | --- | --- | --- |
| RiContext | C only | Yes |  |
| RiGetContext | C only | Yes |  |
| Declare | Yes | Yes |  |
| ErrorHandler | Yes | C only | A RIB ErrorHandler is read and dropped. |
| RiErrorIgnore | C only | Yes |  |
| RiErrorPrint | C only | Yes |  |
| RiErrorAbort | C only | Yes |  |
| RiLastError | C only | Yes |  |
| RiGaussianFilter | C only | Yes |  |
| RiBoxFilter | C only | Yes |  |
| RiTriangleFilter | C only | Yes |  |
| RiCatmullRomFilter | C only | Yes |  |
| RiSincFilter | C only | Yes |  |
| RiProcDelayedReadArchive | C only | No | Does nothing. |
| RiProcRunProgram | C only | No | Does nothing. |
| RiProcDynamicLoad | C only | No | Does nothing. |
| Standard basis matrices (5) | C only | Yes |  |
| `RI_*` token constants | C only | Yes | Names only; a named feature may be unsupported. |

## RIB only

| Request | Parsed | Supported | Note |
| --- | --- | --- | --- |
| version | Yes | No | The number is read and ignored. |
| `#` and `##` comments | Yes | No | Structure comments are discarded. |
| IfBegin | Yes | No | Both branches always render. |
| ElseIf | Yes | No |  |
| Else | Yes | No |  |
| IfEnd | Yes | No |  |
| ArchiveBegin | No | No | Skipped, so the block renders in place. |
| ArchiveEnd | No | No |  |

gman skips any other request with one warning. It reads plain and gzip'd RIB; binary-encoded RIB is
unsupported.
