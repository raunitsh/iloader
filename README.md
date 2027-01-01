# iLoader

Signs and installs `.ipa` files on iPhone/iPad from Linux, using a free Apple ID. Native Wayland GUI.

## Build

```sh
git submodule update --init --recursive
cmake --preset dev          # clang + Ninja, Debug, into build/
cmake --build build
./build/iloader
./build/iloader-tests [name-substring]
```

Requires clang, clang-tidy, clang-format (22+), cmake, ninja, python3.

## Rules

Enforced by `cmake --build build --target check` (also `tools/check.sh build`) and by the git hooks
in `tools/hooks` (enable once per clone with `git config core.hooksPath tools/hooks`).

| Rule | Enforced by |
|---|---|
| Formatting follows `_clang-format`, every scope's `{` on its own line | `tools/check_format.sh` |
| Variables only at the top of a function (no for-init, range-for, if/switch/while declarations, nested-scope declarations) | `iloader-decls-at-top` |
| No `auto` | `iloader-no-auto` |
| No lambdas (sorting uses a struct with `static bool Less`) | `iloader-no-lambda` |
| No `goto` | `iloader-no-goto` |
| Macros don't declare variables | `iloader-no-macro-decls` |
| Functions/methods/types/constants `CamelCase`; variables/params/members `lower_snake`; macros `UPPER_SNAKE` | `readability-identifier-naming` |
| `nullptr`, never `0`/`NULL` | `modernize-use-nullptr` |
| No C++ standard library: only runtime-free headers, `#pragma once`, `lower_snake` file names | `tools/check_includes.sh` |
| Binaries depend on libc only, no libstdc++/exception runtime | `tools/check_deps.sh` + `-fno-exceptions -fno-rtti -nostdlib++` |
| No global constructors/destructors, warnings are errors | compiler flags |
| No `Co-Authored-By` in commit messages | `tools/hooks/commit-msg`, `tools/check_commits.sh` |

The `iloader-*` checks live in a clang-tidy plugin (`tools/lint`), with fixtures in `tools/lint/tests`
that the check run verifies first. The plugin is dev tooling built on LLVM, so the rules above don't apply to it.

## Layout

```
src/rt/         runtime: types, Vec, String/StrView, Result/Status, Sort, log, panic, epoll EventLoop, C++ ABI stubs
src/main.cpp    entry point
tests/          iloader-tests (table-driven, no framework)
tools/          check scripts, git hooks, clang-tidy plugin
third_party/    mbedTLS 3.6 (submodule)
```
