# Contributing to GMAN

Bug reports, fixes and features are all welcome.

## Make a pull request

1. Fork the repo and branch from `main`.
2. Add tests for anything that changes behavior.
3. Update the docs when you change what they describe.
4. Make the checks below pass.
5. Open the pull request.

Every commit in this repo is required to maintain linear history. Always rebase
your change, or we will rebase and force push it before merging. If the rebase
causes a merge conflict, it may block your change.

You don't have to change `CHANGELOG.md`. If you do, the maintainer will likely
rewrite your entry at release time.

## Run the checks

```sh
cmake --preset dev && cmake --build build --parallel
ctest --test-dir build --output-on-failure
cmake --build build --target format-check
```

GitHub runs these and a few more on your pull request.

## Test your change

Check that each new test fails when you break the code it covers. Tests must
not use the network or read files outside the repo.

Regenerate a golden image only when you can explain why the pixels moved, never
to make a failing test pass.

## Write your commits

Use [Conventional Commits](https://www.conventionalcommits.org) in lower case,
such as `fix(raytracer): …`.

Please sign your commits. If you can't, say so in the pull request and the
maintainer will sign them for you; you stay their author.

## Match the style

Match the file you are in. Format your code with clang-format 23, which
`pip install clang-format==23.1.5` installs.

Start each new source file with the SPDX tag, your copyright line and the
license notice, as the other files do.

## Report a bug

Open an issue that says what you did, what you expected and what you got. If a
scene renders wrong, include the smallest `.rib` file that shows it and the
image you got.

## Use an AI agent

Point your agent at `AGENTS.md`, which holds the conventions and checks it must
follow.

## License

GMAN is distributed under the GNU Lesser General Public License, version 2.1 or
later. By contributing you agree that your contributions are licensed under the
same terms.
