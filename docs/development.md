# Working on this repository

## Formatting

`.clang-format` is the same style the previous ZotbinsCore used — LLVM base,
Allman braces, 4-space indent, no column limit — so editors and habits carry
over unchanged.

Everything under `components/` and `main/` is expected to conform. There are no
exemptions, because this project vendors no third-party sources.

```powershell
# Format in place
clang-format --style=file -i components/usage_sensor/usage_sensor.c

# Check without writing (what CI does)
clang-format --style=file components/usage_sensor/usage_sensor.c | diff - components/usage_sensor/usage_sensor.c
```

A copy of clang-format ships with the ESP-IDF toolchain:

```
<esp-idf tools>/esp-clang/<version>/esp-clang/bin/clang-format
```

Note that the style does **not** align consecutive assignments, so designated
initializers come out as `.name = x` rather than `.name  = x`. If the team would
rather have the aligned look, add `AlignConsecutiveAssignments: Consecutive` to
`.clang-format` and reformat everything in one commit.

## Continuous integration

Two workflows, both on push and pull request.

| Workflow | What it does |
|---|---|
| `.github/workflows/build.yml` | Compiles for esp32 against ESP-IDF **v5.5.1** |
| `.github/workflows/format.yml` | clang-format lint over `components main` |

The IDF version in `build.yml` is pinned on purpose and should be changed in the
same commit as any local upgrade. The previous repository built CI against
v5.3.1 while its `dependencies.lock` declared v5.5.1, which meant a green CI run
said nothing about whether the project built on a developer's machine.

CI compiles. It does not run anything — there is no test suite yet.

## What is tracked

Committed: `components/`, `main/`, `docs/`, `README.md`, `CMakeLists.txt`,
`partitions.csv`, `sdkconfig.defaults`, `.clang-format`, `.clangd`,
`.devcontainer/`, `.github/`.

Ignored, and the reasons worth knowing:

| Ignored | Why |
|---|---|
| `sdkconfig` | Generated and machine-local. **This is the file that leaked a live Wi-Fi SSID and password in the previous repository.** `sdkconfig.defaults` is the tracked one. |
| `/tmp/` | The reference clone of the old firmware, ~79 MB with its own `.git`. |
| `.vscode/*` | The ESP-IDF extension writes absolute toolchain paths into `settings.json` and `c_cpp_properties.json`. `extensions.json` is exempted. |
| `build/`, `managed_components/`, `compile_commands.json` | Build output. |
| `*.pem`, `*.key`, `*.crt`, `credentials/` | AWS IoT and TLS material, never committed. |

Two subtleties in `.gitignore` that are easy to break:

- `.clangd/` has a trailing slash. The `.clangd` *file* at the root is tracked
  configuration; only the cache directory is ignored.
- `.vscode/*`, not `.vscode/`. Git does not descend into an ignored directory,
  so `!.vscode/extensions.json` would never fire under `.vscode/`.

`dependencies.lock` is tracked deliberately: it pins the component versions a
build resolved to.

## The reference clone

`tmp/ZotbinsCore` is a checkout of the [previous firmware](https://github.com/zotbins/ZotbinsCore),
kept for reference and ignored by git. This project shares no code with it.

Treat it as read-only. Several of the decisions in this repository exist
specifically to avoid bugs in that one, and those are recorded where the
decision lives rather than here — see the driver rationale in
[components.md](components.md) and the boot ordering in
[architecture.md](architecture.md#boot-sequence).

Moving the clone outside the project directory entirely is tidier if you would
rather not carry 79 MB around; nothing references its path.

## Versioning

ESP-IDF derives the application version from `git describe`. Until the
repository has tags, builds log:

```
Could not use 'git describe' to determine PROJECT_VER
```

Tagging releases makes `esp_app_get_description()->version` meaningful, which
starts to matter as soon as OTA exists.
