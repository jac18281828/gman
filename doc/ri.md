# RenderMan requests in GMAN

This table lists every request of the RenderMan Interface, says what each one is for and shows how far
gman carries it out.

- **Parsed.** gman recognizes the request in a RIB file and reads its arguments. "C only" marks a
  function that has no RIB request.
- **Supported.** gman acts on the request; the note gives its limits. "C only" means that the call
  works from a C program and the RIB request does not.
- **RenderMan version.** The first edition of the RenderMan Interface Specification, from 3.1 on, that
  has the request. 3.1 dates from 1989 and 3.2 from 2000. "3.3 draft" marks a request from Pixar's
  draft of the next edition, which its own renderer has read since PRMan 10.

A row with "No" or "C only" under Supported is work still to do. A request named without `Ri` is the
C function `Ri` plus that name, and `RiFoo` shares a row with `RiFooV`.

## Graphics state and blocks

| Request | Description | RenderMan version | Parsed | Supported | Note |
| --- | --- | --- | --- | --- | --- |
| RiBegin | Starts the renderer and its default state. | 3.1 | C only | Yes | Name picks the renderer; a ".rib" name writes RIB. |
| RiEnd | Ends rendering and frees the renderer. | 3.1 | C only | Yes |  |
| FrameBegin | Starts one frame of an animation. | 3.1 | Yes | Yes |  |
| FrameEnd | Ends the frame and restores the options. | 3.1 | Yes | Yes |  |
| WorldBegin | Fixes the options and the camera, and starts the scene. | 3.1 | Yes | Yes |  |
| WorldEnd | Ends the scene and renders it. | 3.1 | Yes | Yes |  |
| AttributeBegin | Saves the attributes and the transform. | 3.1 | Yes | Yes |  |
| AttributeEnd | Restores the saved attributes and transform. | 3.1 | Yes | Yes |  |
| TransformBegin | Saves the transform. | 3.1 | Yes | Yes |  |
| TransformEnd | Restores the saved transform. | 3.1 | Yes | Yes |  |

## Options

| Request | Description | RenderMan version | Parsed | Supported | Note |
| --- | --- | --- | --- | --- | --- |
| Format | Sets the picture's width, height and pixel shape. | 3.1 | Yes | Yes |  |
| FrameAspectRatio | Sets the frame's width divided by its height. | 3.1 | No | C only | RIB skips it with a warning. |
| ScreenWindow | Sets the part of the image plane that the picture shows. | 3.1 | Yes | Yes |  |
| CropWindow | Renders only a rectangle of the picture. | 3.1 | Yes | Yes |  |
| Projection | Sets how the camera projects the scene, such as in perspective. | 3.1 | Yes | Yes | Any name but "orthographic" renders as perspective. |
| Clipping | Sets the nearest and farthest depth to draw. | 3.1 | Yes | Yes | Z-buffer only; both tracers ignore it. |
| ClippingPlane | Cuts the scene with a plane of any direction. | 3.2 | No | No | The C function is missing too. |
| DepthOfField | Sets the lens's f-stop, focal length and focus distance. | 3.1 | Yes | No |  |
| Shutter | Sets when the shutter opens and closes. | 3.1 | Yes | No | No motion blur; reaches only an Imager's time and dtime. |
| PixelVariance | Sets how much a pixel may differ from its true value. | 3.1 | Yes | Yes | Path tracer only. |
| PixelSamples | Sets the samples taken across and down a pixel. | 3.1 | Yes | Yes |  |
| PixelFilter | Sets the filter that blends samples into a pixel. | 3.1 | Yes | Yes |  |
| Exposure | Sets the gain and gamma of the picture. | 3.1 | Yes | Yes |  |
| Imager | Names a shader that works on finished pixels. | 3.1 | Yes | Yes | Ships "background"; any other name loads a plugin. |
| Quantize | Sets how colours or depths become integers. | 3.1 | Yes | Yes | "rgba" only; "z" is stored and unused. |
| Display | Names the picture, its file type and its channels. | 3.1 | Yes | Yes | File output only; depth modes are refused. |
| Hider | Chooses how hidden surfaces are removed. | 3.1 | Yes | No |  |
| ColorSamples | Sets how many numbers make a colour. | 3.1 | Yes | No | Three samples only; other counts make Color fail. |
| RelativeDetail | Scales every level of detail. | 3.1 | Yes | No |  |
| Option | Sets one of the renderer's own options. | 3.1 | Yes | Yes | The names in the next table. |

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

| Request | Description | RenderMan version | Parsed | Supported | Note |
| --- | --- | --- | --- | --- | --- |
| Color | Sets the surface colour. | 3.1 | Yes | Yes |  |
| Opacity | Sets how opaque the surface is in each colour. | 3.1 | Yes | Yes |  |
| TextureCoordinates | Sets the texture coordinates of a surface's corners. | 3.1 | Yes | Yes | Patches; quadrics in z-buffer; PatchMesh in tracers. |
| Surface | Names the shader that colours a surface. | 3.1 | Yes | Yes | Eight shipped, no "constant"; other names load plugins. |
| Atmosphere | Names a shader for fog between the camera and the surface. | 3.1 | Yes | No | Shader never runs; a missing one stops the render. |
| Interior | Names a shader for the space inside a solid. | 3.1 | No | No | C call loads a volume shader that never runs. |
| Exterior | Names a shader for the space outside a solid. | 3.1 | No | No | C call loads a volume shader that never runs. |
| ShadingRate | Sets the largest area, in pixels, that one shade covers. | 3.1 | Yes | Yes | Z-buffer only. |
| ShadingInterpolation | Chooses flat or smooth colour between shades. | 3.1 | Yes | No |  |
| Matte | Makes an object cut a hole in the picture. | 3.1 | Yes | No |  |
| Bound | Gives a box that contains the objects that follow. | 3.1 | No | No |  |
| Detail | Gives the box whose size on screen sets the level of detail. | 3.1 | Yes | No |  |
| DetailRange | Sets the sizes at which an object is drawn. | 3.1 | Yes | No |  |
| GeometricApproximation | Sets how closely flat pieces follow a curved surface. | 3.1 | Yes | No |  |
| Orientation | Sets which side of a surface is its outside. | 3.1 | Yes | C only | Z-buffer. In RIB, it has no effect and stops ReverseOrientation. |
| ReverseOrientation | Swaps the inside and the outside. | 3.1 | Yes | Yes | Z-buffer only; no effect after any RIB Orientation. |
| Sides | Sets whether a surface shows one side or both. | 3.1 | Yes | Yes | Z-buffer only. |
| Displacement | Names a shader that moves points of a surface. | 3.1 | Yes | No | Shader never runs; a missing one stops the render. |
| Attribute | Sets one of the renderer's own attributes. | 3.1 | Yes | No | No attribute name has an effect. |

## Lights

| Request | Description | RenderMan version | Parsed | Supported | Note |
| --- | --- | --- | --- | --- | --- |
| LightSource | Adds a light. | 3.1 | Yes | Yes | ambientlight, distantlight, pointlight, spotlight, domelight; no plugins. |
| AreaLightSource | Makes the surfaces that follow give light. | 3.1 | Yes | Yes | Tracers only; spheres, disks, polygons, patches, subdivisions emit. |
| Illuminate | Turns a light on or off for the surfaces that follow. | 3.1 | Yes | Yes |  |

## Transforms

| Request | Description | RenderMan version | Parsed | Supported | Note |
| --- | --- | --- | --- | --- | --- |
| Identity | Clears the transform. | 3.1 | Yes | Yes |  |
| Transform | Replaces the transform with a matrix. | 3.1 | Yes | Yes |  |
| ConcatTransform | Adds a matrix to the transform. | 3.1 | Yes | Yes |  |
| Perspective | Adds a perspective projection to the transform. | 3.1 | No | C only | Its matrix is singular, so later geometry vanishes. |
| Translate | Moves the objects that follow. | 3.1 | Yes | Yes |  |
| Rotate | Turns the objects that follow about an axis. | 3.1 | Yes | Yes |  |
| Scale | Scales the objects that follow along each axis. | 3.1 | Yes | Yes |  |
| Skew | Slants the objects that follow from one direction toward another. | 3.1 | Yes | C only | A RIB Skew is read and dropped. |
| CoordinateSystem | Names the current coordinate system. | 3.1 | Yes | Yes |  |
| CoordSysTransform | Returns to a named coordinate system. | 3.2 | Yes | Yes |  |
| TransformPoints | Moves points from one named system to another. | 3.1 | C only | No | Returns null. |
| Deformation | Names a shader that bends the space. | 3.1 | No | No |  |

## Geometry

| Request | Description | RenderMan version | Parsed | Supported | Note |
| --- | --- | --- | --- | --- | --- |
| Polygon | Draws one convex polygon. | 3.1 | Yes | Yes |  |
| GeneralPolygon | Draws a polygon that may be concave or have holes. | 3.1 | Yes | Yes |  |
| PointsPolygons | Draws convex polygons that share points. | 3.1 | Yes | Yes |  |
| PointsGeneralPolygons | Draws general polygons that share points. | 3.1 | Yes | Yes |  |
| Basis | Sets the kind of curve that cubic patches use. | 3.1 | Yes | Yes |  |
| Patch | Draws one bilinear or bicubic patch. | 3.1 | Yes | Yes | "P" only; "Pz" and "Pw" draw nothing. |
| PatchMesh | Draws a grid of patches. | 3.1 | Yes | Yes | "P" only. |
| NuPatch | Draws a NURBS surface. | 3.1 | Yes | Yes | Z-buffer only. |
| TrimCurve | Cuts NURBS surfaces along curves. | 3.1 | Yes | No |  |
| SubdivisionMesh | Draws a smooth surface from a coarse mesh. | 3.2 | Yes | Yes | "catmull-clark" only. RIB output brackets the tag list, including an empty list. |
| Sphere | Draws a sphere or a part of one. | 3.1 | Yes | Yes |  |
| Cone | Draws a cone. | 3.1 | Yes | Yes |  |
| Cylinder | Draws a cylinder. | 3.1 | Yes | Yes |  |
| Hyperboloid | Draws the surface that a turning line sweeps. | 3.1 | Yes | Yes |  |
| Paraboloid | Draws a paraboloid. | 3.1 | Yes | Yes |  |
| Disk | Draws a disk. | 3.1 | Yes | Yes |  |
| Torus | Draws a torus. | 3.1 | Yes | Yes |  |
| Points | Draws many small particles. | 3.2 | Yes | No | Draws nothing, without a warning. |
| Curves | Draws thin ribbons, such as hair. | 3.2 | Yes | No | Draws nothing, without a warning. |
| Blobby | Draws soft shapes that melt together. | 3.2 | Yes | No | Draws nothing, without a warning. |
| Procedural | Makes geometry when the renderer needs it. | 3.1 | Yes | No |  |
| Geometry | Draws one of the renderer's own shapes. | 3.1 | No | No |  |

## Solids and objects

| Request | Description | RenderMan version | Parsed | Supported | Note |
| --- | --- | --- | --- | --- | --- |
| SolidBegin | Starts a solid or a union, intersection or difference. | 3.1 | Yes | No | No CSG; every solid draws as plain surfaces. |
| SolidEnd | Ends the solid. | 3.1 | Yes | No |  |
| ObjectBegin | Starts an object to store for reuse. | 3.1 | Yes | No | Its geometry draws where defined, only inside the world. |
| ObjectEnd | Ends the stored object. | 3.1 | Yes | No |  |
| ObjectInstance | Draws a copy of a stored object. | 3.1 | Yes | No | Draws nothing. |

## Motion

| Request | Description | RenderMan version | Parsed | Supported | Note |
| --- | --- | --- | --- | --- | --- |
| MotionBegin | Starts values that change over the shutter time. | 3.1 | Yes | No | No blur: first transform, last attribute, all geometry. |
| MotionEnd | Ends the moving values. | 3.1 | Yes | No |  |

## External resources

| Request | Description | RenderMan version | Parsed | Supported | Note |
| --- | --- | --- | --- | --- | --- |
| MakeTexture | Makes a texture file from a picture. | 3.1 | Yes | Yes | TIFF input only; filter and widths ignored. |
| MakeBump | Makes a bump map from a picture. | 3.1 | Yes | No |  |
| MakeLatLongEnvironment | Makes an environment map from one panorama. | 3.1 | Yes | Yes | TIFF input; shinymetal ignores the map under the path tracer. |
| MakeCubeFaceEnvironment | Makes an environment map from six pictures. | 3.1 | Yes | No |  |
| MakeShadow | Makes a shadow map from a depth picture. | 3.1 | Yes | No |  |
| ArchiveRecord | Writes a comment into a RIB file. | 3.1 | Yes | No | No C definition: a C program fails to link. |
| ReadArchive | Reads another RIB file at this place. | 3.2 | Yes | Yes | RIB only: RiReadArchive is declared but never defined. |

## C API utilities

| Request | Description | RenderMan version | Parsed | Supported | Note |
| --- | --- | --- | --- | --- | --- |
| RiContext | Switches to another open renderer. | 3.2 | C only | Yes |  |
| RiGetContext | Returns the current renderer. | 3.2 | C only | Yes |  |
| Declare | Gives a parameter's type. | 3.1 | Yes | Yes |  |
| ErrorHandler | Sets the function that receives errors. | 3.1 | Yes | C only | A RIB ErrorHandler is read and dropped. |
| RiErrorIgnore | Ignores errors. | 3.1 | C only | Yes |  |
| RiErrorPrint | Prints errors and carries on. | 3.1 | C only | Yes |  |
| RiErrorAbort | Prints an error and stops the program. | 3.1 | C only | Yes |  |
| RiLastError | Holds the code of the last error. | 3.1 | C only | Yes |  |
| RiGaussianFilter | Gaussian pixel filter. | 3.1 | C only | Yes |  |
| RiBoxFilter | Box pixel filter. | 3.1 | C only | Yes |  |
| RiTriangleFilter | Triangle pixel filter. | 3.1 | C only | Yes |  |
| RiCatmullRomFilter | Catmull-Rom pixel filter. | 3.1 | C only | Yes |  |
| RiSincFilter | Sinc pixel filter. | 3.1 | C only | Yes |  |
| RiProcDelayedReadArchive | Reads a RIB file when its geometry is needed. | 3.2 | C only | No | Does nothing. |
| RiProcRunProgram | Runs a program that writes RIB. | 3.2 | C only | No | Does nothing. |
| RiProcDynamicLoad | Calls a plugin that makes geometry. | 3.2 | C only | No | Does nothing. |
| Standard basis matrices (5) | Bezier, B-spline, Catmull-Rom, Hermite and power. | 3.1 | C only | Yes |  |
| `RI_*` token constants | Names for the standard words, such as `RI_RGBA`. | 3.1 | C only | Yes | Names only; a named feature may be unsupported. |

## RIB only

| Request | Description | RenderMan version | Parsed | Supported | Note |
| --- | --- | --- | --- | --- | --- |
| version | Gives the version of the RIB format. | 3.1 | Yes | No | The number is read and ignored. |
| `#` and `##` comments | `#` starts a comment; `##` starts a hint about the file. | 3.1 | Yes | Yes | Skipped; the hints have no effect. |
| IfBegin | Starts requests that run only if a test is true. | 3.3 draft | Yes | No | Both branches always render. |
| ElseIf | Adds another test. | 3.3 draft | Yes | No |  |
| Else | Starts requests that run if every test is false. | 3.3 draft | Yes | No |  |
| IfEnd | Ends the tests. | 3.3 draft | Yes | No |  |
| ArchiveBegin | Starts requests to store under a name. | 3.3 draft | No | No | Skipped, so the block renders in place. |
| ArchiveEnd | Ends the stored requests. | 3.3 draft | No | No |  |

gman skips any other request with one warning. It reads plain and gzip'd RIB; binary-encoded RIB is
unsupported.
