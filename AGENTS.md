# AGENTS.md

GMAN — a RenderMan-compatible renderer in C++20, for macOS, Linux and Windows.

## Workflow
1. Summarize current behavior and invariants before proposing edits.
2. **Ask each time:** dependencies, cross-module or public-API refactors, file
   deletions, CI or build-preset changes.
3. **Always ask:** merging to `main`, opening a PR, tags, force ops.

## C++ Style & Design
- Prioritize correctness, then clarity, convention and reviewability over
  cleverness.
- Keep diffs focused. A behavior change gets its own commit.
- Write small, single-purpose functions with early returns.
- Declare locals with `auto`.
- Prefer RAII and the rule of zero. An owner allocates and frees; no naked `new`
  or `delete`.
- Name constants, and take mathematical ones from `<numbers>`.
- Build strings with `std::string` and `std::format`, never the C string
  functions.
- Write comments that explain enduring intent or constraints. Delete dead code.
- Compute in `gman::Real`, or in `gman::WideReal` for more precision; never
  spell `double`.
- Keep `RtFloat` and the other `Rt…` types at the RenderMan API; use C++ types
  elsewhere.
- `Real` and `RtFloat` are both `float`, so no compiler reports a mix-up. Convert
  by value; never pass or cast a pointer to one as a pointer to the other.
- A parameter that takes the caller's array is `RtFloat*`, a caller's `void*` is
  read as `RtFloat`, and the callee converts as it copies.
- Read a parameter list's reals through `floatData` or `floats`.
- Ordinary input never forms a NaN or an infinity. Guard gman's own boundaries,
  such as an empty polygon, not values chosen to overflow `Real`.

## Naming
- Name by meaning, not by type or pattern.
- Use `State`, `Context` or `Manager` only where a real contrast requires it.
- A class at global scope carries the `GMAN` prefix; a name in a namespace sheds
  it.
- Lower-case filenames; `methodName`, `SymbolName`.

## Abstraction
- Abstract to remove duplication or enforce an invariant.
- Prefer concrete domain types over generic wrappers.

## Architecture
- A file's directory names its library, and a library depends only on those below
  it.
- Code lives where it is used. When a second library needs it, it moves to the
  lowest library that both already link.
- Core holds contracts and RenderMan state. An algorithm that only some renderers
  run lives above it.
- A lower layer that needs an answer from above declares the interface; the upper
  layer implements it.
- A new library needs two users, because each library is an ABI to keep.
- Each shader is one folder and one plugin under `shaders/`, and holds no state.
- Outside tests, reach threads only through `gman::parallelFor` and libtiff only
  through `libgman/gmantiff.h`.
- Every plugin file name, in tests too, comes from `gman::pluginFileName`.
- A declaration that another library uses carries its own library's export macro;
  a plugin's carries `GMAN_PLUGIN_EXPORT`.
- A test build hides a missing macro and Windows builds only after landing, so
  check every declaration of an exported class template and any data a test uses.

## Dependencies and Includes
- Prefer the standard library, and qualify its names with `std::`.
- Include the header that declares each name you use, and no other.
- Forward declare only to break a cycle or to keep a library behind its seam.

## Tests
- Test gman's behavior and contracts, not the language, the platform, a
  dependency or the test harness, except its golden comparison.
- No test scans the source for a style rule or injects an allocation failure.
- Avoid vacuous tests: breaking the target code must fail a test.
- Prove several breaks from one build: in a throwaway copy, put each behind a
  runtime switch that is read once, at load. A `getenv` in a render loop makes
  every thread wait on one lock.
- Add or update tests for every behavior change.
- Tests are hermetic: no network, no files outside the tree.
- A unit test proves one function or API. It runs far below 1 s and does no I/O.
- An integration test couples subsystems. Shrink its scene until it runs in
  5–15 s, never above 60 s.
- Write one `tests/<name>_test.cpp` per test with `tests/check.h`, and register
  it with `LABELS unit` or `LABELS integration`. Golden renders use
  `tests/goldenimage.h`; processes start through `tests/rungman.h`.
- Regenerate a golden image only for a reviewed behavior change, and say so in the
  commit.
- Every renderer reads each card in `samples/greycard/` whose light it renders at
  the card's closed-form value. Fix a failing card; never pin it.
- Skip a test on a platform only when its mechanism cannot work there; otherwise
  fix gman.
- Pin a known defect with `WILL_FAIL TRUE`, and remove the pin with the fix.
- The memory rig, `tests/memoryrig/memoryrig.py`, runs every `tests/rib` scene
  under ASan and valgrind, so no test checks for leaks. A scene gman must refuse
  gets a line in its `expected.txt`.
- Name a new C API or RIB writer test in `memory.yml`, because the rig cannot
  reach it.

## RIB authoring
- **Handedness and matrix convention.** Camera looks down `+z`, left-handed.
  CTM is row-vector `p * M`, composed `CTM_new = Local . CTM_old`; the
  projection matrices (`prjPersp`/`prjOrtho`) use a different layout.
  `RiWorldBegin` does not reset the CTM. Shaders see camera space.
- Primitive normals transform by the CTM's inverse transpose; face normals are
  already in camera space.
- Fixtures put the camera at `Translate 0 0 5` before `WorldBegin`.
- One scene, one thing.
- **The desync convention.** A request fixture is the request under test, then
  a `Sphere`, so a mis-counted parameter list fails the next parse.
- Record a third-party RIB's source, commit and license in `tests/rib/README`.
- `gmanribtokenize.cpp` and `gmanribparse.cpp` define the supported requests.
- Model a shader on `shaders/matte/matte.cpp`, and read its parameters through
  `gmanshaderparams.h`. `gmansurfaceshader.h` documents each override.

## Completion Gates

Before marking work complete, run and report:

```sh
cmake --preset dev && cmake --build build --parallel
ctest --test-dir build --output-on-failure
cmake --build build --target format-check
cmake --build build --target tidy-check
```

Run them on macOS or Linux, with clang-format 23 and clang-tidy 22.1.8 on `PATH`.
If a gate stays red after a genuine fix attempt, stop and report the error.

## Commits
- Conventional Commits, signed, with a lower-case subject and lines within 100
  columns.
- Commit to a branch. `main` takes changes only through a pull request, with
  signed commits and linear history.

## Release
- The version lives in `CMakeLists.txt` and the `CHANGELOG.md` heading.
- Open a pull request for the release commits, and tag once they are on `main`.
- A patch release leaves installed headers as a plugin compiled them: no changed
  or added declaration, layout or inline body. The first such change after a tag
  raises the minor version in the same pull request.

### Changelog
- An entry is written when its release is cut, and it becomes the GitHub release
  notes. It says what breaks, what is new and how risky the upgrade is.
- The heading is `X.Y.Z (YYYY-MM-DD)` at the start of a line. `release.yml` cuts
  the notes at these headings, so no other line starts with a version and a
  parenthesis.
- The first line is **Breaking.** or **Incremental.** and one sentence: what a
  user must change, or what the release brings when nothing needs changing.
- A **Breaking.** release raises the minor version, and a patch release is
  **Incremental.** A plugin loads into every gman of its major and minor version
  and into no other.
- **Breaking changes**, **New** and **Fixed** follow in that order; leave out an
  empty one.
- A change goes under **Breaking changes** when it makes a user rebuild, relink
  or edit a scene or script, or when it changes by design how an existing scene
  renders something it already rendered. A release with any is **Breaking.** A
  bug fix that moves pixels goes under **Fixed**.
- Each bullet states one change as it now stands, in the present tense, and names
  the request, option, header, symbol or message the user meets.
- Leave out how a change was found or built, tests, CI, refactors and
  documentation, unless a user acts on them.
