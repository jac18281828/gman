# Contributing to GMAN

Contributions are welcome: a bug report, a fix, a scene that renders wrong or
a whole subsystem. Plenty is open — shadows, trimmed `NuPatch`, `Points` and
`Curves`, and most of the RISpec beyond the primitives CHANGELOG.md records as
rendering.

## Pull requests

1. Fork the repo and branch from `main`.
2. Add tests for anything that changes behavior.
3. Update the docs when you change what they describe.
4. Make the checks below pass.
5. Open the pull request.

`main` only ever fast-forwards. Rebase rather than merge.

## Before you push

```sh
cmake --preset dev && cmake --build build --parallel
ctest --test-dir build --output-on-failure
ctest --test-dir build -L unit
cmake --build build --target format-check
```

The second `ctest` is the fast loop: it runs the unit tests alone. CI runs
both kinds on every pull request.

Green on every command above, and green in CI. CI also runs a sanitizer
build, valgrind and gcc alongside clang, so it catches what one local build
cannot. CI builds and tests on Windows under cl and clang-cl and on macOS
only on pushes to `main`, so a pull request's checks leave those out. The
devcontainer in `.devcontainer/` carries the same toolchain.

## Tests

Add tests for behavior changes, and prove each one fails when its target
breaks: break the code on purpose, watch the test go red, put it back. A
vacuous test covers nothing. Tests are hermetic: no network, no files outside
the checked-in tree.

Golden images are checked in. Regenerate one only when the pixels moved for a
reason you can explain, never to turn a red test green.

## Commits

[Conventional Commits](https://www.conventionalcommits.org), signed.
`commitlint.config.js` holds the rules and CI runs them, so let it tell you
rather than reading a list here.

## Signing commits

Sign your commits so anyone can verify who wrote them. Git records the
author that `user.name` and `user.email` give, and anyone can set those; a
signature proves the author's key made the commit. `main` only
fast-forwards, so your signature lands intact. Every commit in a release
then traces to its author's key, and that chain of custody lets a user trust
a tarball built from this repository.

To sign, add an SSH or GPG key to GitHub as a signing key, then:

```sh
git config --global gpg.format ssh          # omit for GPG
git config --global user.signingkey ~/.ssh/id_ed25519.pub
git config --global commit.gpgsign true
```

GitHub then marks each commit Verified. If you cannot sign, say so in
the pull request: the maintainer signs your commits when landing them, and
you stay their author.

## Changelog

A release's `CHANGELOG.md` entry is its GitHub release notes, and it answers
what a user asks before upgrading: what breaks, what is new and how risky the
upgrade is.

The maintainer writes the entry when cutting the release, so a pull request
need not touch `CHANGELOG.md`; one that adds a bullet is welcome, and the
maintainer edits it to the rules below.

- The heading is `X.Y.Z (YYYY-MM-DD)` at the start of a line; `release.yml`
  cuts the release notes at these headings, so no other line starts with a
  version and a parenthesis.
- The first line is the verdict, **Breaking.** or **Incremental.**, and one
  sentence: what a user must change, or what the release brings when nothing
  needs changing. A **Breaking.** release raises the minor version, and a patch
  release is **Incremental.**: a plugin loads into every gman of its major and
  minor version and into no other.
- A change goes under **Breaking changes** when it makes a user rebuild,
  relink, or edit a scene or script, or when it changes by design how an
  existing scene renders something it already rendered. A release with any is
  **Breaking.** A bug fix that moves pixels goes under **Fixed**.
- **Breaking changes**, **New** and **Fixed** follow in that order; leave out
  an empty one.
- Each bullet states one change as it now stands, in the present tense, and
  names the request, option, header, symbol or message the user meets.
- Leave out how a change was found or built, tests, CI, refactors and
  documentation, unless a user acts on them.

## Style

The tree is clang-format clean under clang-format 23
(`pip install clang-format==23.1.5`); format before you commit. Otherwise
match the file you are in: lower-case filenames, `GMAN`-prefixed globals,
`methodName` and `SymbolName`, implementation in `.cpp`, RenderMan API
types, guarded headers.

## Bug reports

Open an issue with a summary, the steps to reproduce, what you expected and
what you got.

For a rendering bug, **the `.rib` file is the reproduction**. A scene small
enough to read beats a description of one. Attach the image you got and say
what you expected instead. `tests/rib/` shows the house style for a minimal
scene.

## Working with an AI agent

`AGENTS.md` is the brief for AI agents working in this repo: the principles a
change is judged by, and the coordinate-space traps that are expensive to
rediscover.
Point your agent at it.

## License

GMAN is distributed under the GNU Lesser General Public License, version 2.1
or later. By contributing you agree that your contributions are licensed under
the same terms. Every source file carries an SPDX tag and the licence notice;
new files should carry both, plus your own copyright line.

