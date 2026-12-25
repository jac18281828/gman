# AGENTS.md

GMAN — a RenderMan-compatible renderer in C++20, for macOS, Linux and Windows.

## Workflow
1. Summarize current behavior and invariants before proposing edits.
2. **Ask each time** — dependencies, cross-module or public-API refactors, file
   deletions, CI or build-preset changes.
3. **Always ask** — merging to `main`, opening a PR, tags, force ops.

## C++ Style & Design
- Correctness first; then idiomatic, reviewable C++.
- Small functions, early returns, shallow nesting.
- A conditional expression (`?:`) picks between two plain values on one line;
  anything longer, or a branch that calls or builds something, is an `if`.
- Small diffs, no cosmetic churn. A behavior change gets its own commit, named
  as such.
- New code declares locals with `auto`: `const auto x = expr;`, `auto const& r`,
  `auto const* p`.
- A floating-point constant is `constexpr T k = …;`, `T` being the real scalar
  in scope: `gman::Real` in ordinary code, the template's parameter inside a
  template over a real scalar.
- A class template over a real scalar is explicitly instantiated for `RtFloat`
  and `gman::WideReal`.
- RenderMan types (`Rt…`) belong to the RenderMan API: `ri.h`, the `Ri…`
  calls and their implementation. gman's own code, internal or public, uses
  C++ types (`void`, `void*`, `int`, `bool`, `char const*`). New code follows
  this; existing code converts only where a change already rewrites it.
- gman's real scalar is `gman::Real`, gman's own choice, which is `float`.
  `RtFloat` belongs to the RenderMan API, and code that calls the API (the RIB
  parser and writer, the C binding) is on its side.
- Never assume a cast between `Real` and `RtFloat` works: treat them as distinct
  types. Both are `float`, so no compiler reports a mix-up; review does. Convert
  the values; for a pointer or array, convert into storage of the other type. A
  `void*` holding the caller's data is read as `RtFloat`; one from gman's own
  storage as `Real`, and a parameter list's reals come from `floatData` or
  `floats`, never a cast of `getPointer`.
- A parameter that takes the caller's array is `RtFloat*`, and the callee
  converts as it copies.
- A class template over a real scalar uses its parameter, not `Real` or
  `RtFloat`; `Real` appears only in its aliases, `RtFloat` only in its explicit
  instantiations.
- Code that needs more precision than `Real` computes in `gman::WideReal`,
  which is `double`, never a spelled `double`, so that its need is named.
- A value type declares no copy, move or destructor; any other special member
  that does nothing is `= default`.
- A spelled type keeps `const` east of a pointer or reference, west of a value.
- Convert spelled locals to `auto` in the files a change touches, in a commit of
  its own; if pixels change, check the renders and regenerate the goldens.
- Build strings with `std::string` and `std::format`: no `sprintf`/`strcpy`/
  `strcat` family, no `new char[`, no `PATH_MAX` outside `tests/`.
- Prefer RAII. A class owning a raw pointer declares or deletes all five
  special members.
- Comments document the code, not the change. No expository or 'my way'
  comments.
- clang-format 23 keeps the tree formatted to `.clang-format`; a change
  keeps it so. `format-check` names `pip install clang-format==23.1.5` for a
  local run and fails on any other major version.

## House Rules
These rules bind every change. Review and lint enforce them, not a test that
scans the tree.
- No commented-out code: delete it; git history keeps it.
- No manifest constant numerics: write a constant `<numbers>` names by its
  standard name, rather than as a literal, a formula such as `std::sqrt(2.0)` or
  a local alias.
- A shader holds no state: no function-local or class `static`
  (`custom-gman-shader-state`) and no `mutable` member (review).
- No naked `new` or `delete`: an owner (`std::vector`, `gman::make`,
  `std::make_unique`) allocates and frees; only the plugin ABI's factory and
  destroy functions use them.
- Ordinary input never forms a NaN or an infinity. Know the machine's limits and
  build well inside them. Test gman's own boundaries, such as an empty polygon or
  a zero-length vector, not the edge of `Real`: a value chosen there to force an
  overflow is not a finding, and code that guards against it is clutter.

## Naming
- Semantic, not pattern-based. Avoid `State`, `Context`, `Manager` without a
  real contrast. Existing names stay.
- The `GMAN` prefix marks global scope: every global-scope class carries it,
  and code in a namespace sheds it, as `gman::gammaCorrected` and
  `gmanshader::plastic` do. A `libgman/` header declares its names in
  `namespace gman`. `ri.h` stays global; the RenderMan interface fixes it
  there.
- Lower-case filenames; `methodName`, `SymbolName`. A shader class takes its
  RIB token as its name: `Surface "plastic"` loads `gmanshader::plastic`.

## Abstraction
- Abstract only to remove duplication or encode an invariant.
- Prefer concrete domain types over generic wrappers.
- `GMANParameterList::getPointer` returns NULL for an absent token; check it,
  or use `gmanshaderparams.h`'s helpers.
- No universal base class; logging is the free functions in `gmanlog.h`.

## Seams
- Threads: only `gman::parallelFor` (`include/gmanparallel.h`).
  `libgman/gmanparallel.cpp` and `libgman/gmanlog.cpp` alone may name a thread
  primitive; `custom-gman-thread-seam` enforces it.
- libtiff: only `libgman/gmantiff.cpp` includes `<tiffio.h>` (`tests/` exempt).
- Plugin file names: only `gman::pluginFileName` (`include/gmanloadable.h`) composes one, from CMake's
  module prefix and suffix. No code spells `lib<name>.so` or `<name>.dll` for a plugin the build
  produces, and `gman_add_plugin` sets no prefix or suffix.
- Symbol visibility follows `BUILD_TESTING`. A test build exports every
  symbol, so tests reach internals; a build with tests off exports only what
  an export macro tags, and `release.yml` ships that build. A declaration
  production code uses outside its own library carries that library's export
  macro: `GMAN_EXPORT` for core, `GMANRAY_EXPORT` for ray, `GMANRASTER_EXPORT`
  for raster. A plugin's entry points and the classes a plugin defines use
  `GMAN_PLUGIN_EXPORT`, which `gman/export.h` defines as dllexport on Windows
  and as default visibility elsewhere; a test's use needs none. The explicit
  instantiation definition of an exported class template uses
  `GMAN_TEMPLATE_EXPORT`, which is empty off Windows. A Windows test build
  exports functions but no data, so a data symbol that a test uses carries its
  export macro.
- An exported class template carries its export macro on every declaration,
  forward declarations included.

## Placement
- A file's directory names its library. A library includes and links only
  libraries below it; `tests/librarylayering_test.cpp` and the linker enforce
  it, so placement is no matter of opinion.
- Code lives where it is needed.  If there is a second user, move it to the
  lowest library that every required location already links, it's least
  ancestor.
- A shader lives in `shaders/<name>/` with its own `CMakeLists.txt`: one
  folder, one plugin. Extra source files for that shader go in its folder;
  code shared between shaders goes to core's shader API.
- Core holds contracts and RI state. An algorithm only some renderers run
  belongs above it: every process loads core, and every plugin's ABI depends
  on it.
- An interface names only types from its own library or below. Where a lower
  layer needs an answer from above it, the lower layer declares the interface
  and the upper layer implements it, as `gman::Occluder`, `gman::Tracer` and
  `GMANPrimitiveFactory` do.
- A new library needs two linkers, one export macro and one public include
  directory: each library is an ABI to keep and, under the LGPL, a surface an
  outside renderer may link.

## Dependencies and Includes
- Prefer the standard library. Qualify standard names with `std::`, which
  avoids ambiguity and namespace collisions. Avoid `using namespace std;`;
  `using namespace gman;` is fine.
- Four include blocks, sorted: standard library, system, libraries, gman.
  `.clang-format` encodes it.
- Each production source and header includes the header that declares every
  name it uses and no header it does not use; `tidy-check` enforces it.
- Forward declarations are forbidden, except to break a cycle. Two stand by
  name: `libgman/gmantiff.h`'s `struct tiff`, which keeps libtiff behind its
  seam, and `renderers/radiosity/gmanradiositymesh.h`'s private nested types,
  which its source file defines.

## Tests
gman has two kinds of test, unit and integration. Each test carries exactly
one ctest label naming its kind, and CI runs both kinds on every pull request.

- **Unit.** A unit test proves the ground truth of one function or API: a
  closed form, an identity or a contract. It runs far below 1 s, does no I/O
  and has no external dependency: it runs no process, loads no plugin, reads
  or writes no file and renders no scene.
- **Integration.** An integration test couples subsystems, or shows the effect
  of adding or removing a feature: a render compared with a golden image, a
  renderer read against a greycard, a driver writing a file. A test that runs
  `gman`, loads a plugin, reads or writes a file, renders a scene or reaches a
  library through gman's own code, such as writing a JPEG, is an integration
  test. Scale it down until it is fast, with a small image, a crop window, few
  samples or a coarse radiosity element size: 5–15 s, never above 60 s.
- One ctest timeout of 120 s, set once in `tests/CMakeLists.txt`, covers every
  test. It catches a hang or a slow runner and is no performance budget. No
  test sets its own `TIMEOUT`; a test that outgrows its target is shrunk,
  never given a longer limit. A test registered after the statement gets no
  timeout, so the statement follows the last registration.
- Test gman's behavior and contracts, function by function; one API may
  depend on another. gman never tests an operating-system or language feature
  (a clock, a thread, `shared_ptr`, `operator new`, `malloc`), a library it
  depends on (libjpeg, libpng, zlib, libtiff, OpenEXR) or the test harness,
  except the golden comparison in `tests/goldenimage.h`, whose false pass no
  other test would show.
- Avoid vacuous tests: breaking the target code must fail a test.
- Prove several breaks from one build. In a throwaway copy, put each break behind
  one runtime switch, such as an environment variable read once, and build it with
  `cmake --build build --parallel -- -k`, which reports every compile error. Run
  the tests with the switch off, where all pass, then once for each break. A
  `constexpr` break takes a build of its own. Never commit the switch.
- Hermetic: no network, no files outside the tree.
- gman handles `bad_alloc`: inject no allocation failure in a test. ASan's leak
  checker and valgrind detect leaks, so no test balances allocations against
  frees.
- Skip a test on a platform only when its mechanism cannot work there. A size,
  ABI or platform assumption in gman is a defect to fix.
- Add or update tests for every behavior change.
- One `tests/<name>_test.cpp` per test, using `tests/check.h`; golden renders
  use `tests/goldenimage.h`. Register it in `tests/CMakeLists.txt` with
  `LABELS unit` or `LABELS integration`.
- A test starts a process only through `tests/rungman.h`, and builds a
  transform from one matrix only through `tests/maketransform.h`.
- Pin a known defect with `WILL_FAIL TRUE` asserting the wanted behavior;
  remove it with the fix.
- Regenerate a golden image only for a reviewed behavior change, and say so
  in the commit.
- `samples/greycard/` holds the exposure standards: every renderer must read
  each card whose light it renders, at its closed-form value. A change to any
  renderer keeps every `greycard_*` test passing; a failing card is a defect to
  fix, never a `WILL_FAIL` pin.
- Memory safety is a rig, not a ctest. `memory.yml` runs
  `tests/memoryrig/memoryrig.py` per renderer under ASan with UBSan and under
  valgrind. Every `tests/rib` scene exits 0 with no report unless
  `tests/memoryrig/expected.txt` says otherwise: a new refusal fixture adds its
  line there, and a scene that runs over 60 s under valgrind gets a valgrind
  skip, with its time, when its manifest line is written; the rig itself ends
  a run only at 600 s. The C API and RIB writer tests run under the
  sanitizers by name in the same workflow. Run the rig locally on a `debug`
  build configured with `-DGMAN_WITH_EXR=ON`:

  ```sh
  python3 tests/memoryrig/memoryrig.py --gman build-debug/gman --tool asan \
    --renderer zbuffer --scratch build/rig
  ```

## RIB authoring
- **Handedness and matrix convention.** Camera looks down `+z`, left-handed.
  CTM is row-vector `p * M`, composed `CTM_new = Local . CTM_old`; the
  projection matrices (`prjPersp`/`prjOrtho`) use a different
  layout. `RiWorldBegin` does not reset the CTM. Shaders see camera space. 
- Primitive normals transform by the CTM's inverse transpose; face normals are
  computed already in camera space.
- Fixtures put the camera at `Translate 0 0 5` before `WorldBegin`.
- One scene, one thing.
- **The desync convention.** A request fixture is the request under test, then
  a `Sphere`, so a mis-counted parameter list fails the next parse.
- Third-party RIB: record source, commit and license in `tests/rib/README`.
- Supported requests: `gmanribtokenize.cpp` and `gmanribparse.cpp` are ground
  truth.
- Shader plugins: subclass `GMANSurfaceShader` in `namespace gmanshader`;
  define `GMANGetLoadableInfo`, `GMANLoadShader` and `GMANDestroyShader` at
  global scope as `extern "C" GMAN_PLUGIN_EXPORT`, build with `gman_add_plugin`.
  See `shaders/matte/matte.cpp`. A shader may override
  `bsdf(GMANSurfaceEnv const&) const` to return the `gman::BSDF` the path
  tracer samples and, where `definesBSDF()` returns true, the ray tracer
  lights through, defaulting to a Lambert lobe of `Cs`; a `bsdf` override
  must not call the base `albedo`, since the two would recurse. A shader
  may override `albedo(GMANSurfaceEnv const&) const` to report its diffuse
  reflectance, defaulting to its BSDF's `rhoD()` clamped to [0, 1].

## Completion Gates

Before marking work complete, run and report:

```sh
cmake --preset dev && cmake --build build --parallel
ctest --test-dir build --output-on-failure
cmake --build build --target format-check
cmake --build build --target tidy-check
```

The gates run on macOS or Linux.

`tidy-check` needs clang-tidy 22.1.8 on `PATH`, installed with `uv tool install
clang-tidy==22.1.8`, as `format-check` needs clang-format 23.

If a gate stays red after a genuine fix attempt, stop and report the error.

## Commits
- Conventional Commits, signed, lower-case `type(scope): subject`, wrapped at
  100 columns: commitlint's limit, not code's 120.
- All commits land on a branch; `main` only fast-forwards.

## Changelog
- A `CHANGELOG.md` entry follows `CONTRIBUTING.md`'s Changelog section: a
  **Breaking.** or **Incremental.** verdict, then **Breaking changes**,
  **New** and **Fixed**, one present-tense change a user meets per bullet.

## Release
- The version lives in `CMakeLists.txt`'s `project(gman VERSION X.Y.Z)` and in
  the `CHANGELOG.md` heading.
- A plugin loads into every gman of its major and minor version and into no
  other, so a patch release changes nothing a plugin compiles against:
  `RtFloat`, `gman::Real`, a declaration in an installed header, a structure's
  layout, a virtual table or what an inline function does. Any such change raises
  the minor version. So does an added declaration: a plugin that uses it fails in
  an earlier patch release.
- The first such change after a tag raises the version in `CMakeLists.txt` in
  the same pull request.
- `README.md` names no version: its tarball names read `gman-X.Y.Z-…`, so a
  release leaves it alone.
