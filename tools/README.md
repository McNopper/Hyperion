# Tools

The scripts in this directory check and support the repository. The Python scripts need
Python 3 and read the repository only, except where the table says otherwise. How the checks
fit into the test workflow is described in [README.md, Testing](../README.md#testing).

| Script | Purpose | Writes |
|--------|---------|--------|
| `check_arch.py` | Checks the include graph of `src/` against the contract in [ARCHITECTURE.md](../ARCHITECTURE.md) | Nothing, except with `--diagram` or `--derive --out` |
| `check_docs_refs.py` | Checks every tracked Markdown file: relative links and, with `--strict`, backticked repository paths must resolve in the clean checkout | Nothing |
| `check_dead.py` | Finds dead code: orphan headers, never-compiled sources, unused `FetchContent` declarations | Nothing |
| `check_tidy.py` | Runs clang-tidy in parallel over the translation units and classifies the findings | A log file next to the compile database |
| `coverage.py` | Builds an instrumented tree, runs the test suites and reports the source coverage of `src/` | The coverage build directory |
| `generate_gallery.ps1` | Renders the 30 screenshot scenes of the README gallery | The screenshot directory |
| `check_exr.cpp` | Source of a small OpenEXR sanity inspector; not built by CMake | Nothing |

`check_dead.exceptions` lists the justified findings of the dead-code check.

---

## Repository checks

The six scripts of this section are the repository checks that every repository of the family
carries; the tools specific to Hyperion follow after them.

### check_arch.py

The architecture check. The `arch` block of [ARCHITECTURE.md](../ARCHITECTURE.md) declares
layers, modules and the permitted includes; the script extracts the include graph of `src/` and
compares the two. What the contract means and how to change it is described in that document.

```powershell
python tools/check_arch.py --repo . --doc ARCHITECTURE.md
```

| Argument | Effect |
|----------|--------|
| `--repo DIR` | Repository to check. Default: the directory that contains `tools/`. |
| `--doc FILE` | Contract document. Default: the first existing `ARCHITECTURE.md` in the repository's `docs` directory, in the repository root or next to this script. |
| `--report` | Also prints the layer stack, the declared edges, every measured module edge with its include count, the external include roots and the refactoring smell proxies. |
| `--json` | Prints the same summary as JSON instead. |
| `--diagram` | Regenerates the diagram section of the document from the rules. This is the only mode that rewrites `ARCHITECTURE.md`. |
| `--derive` | Writes a draft contract that describes the code as it is, to standard output or to the file given with `--out FILE`. An existing draft is never overwritten when nothing was derived. `--scan DIRS` selects the scanned roots. |
| `--selftest` | Runs the script's own test on synthetic repositories in a temporary directory. |
| `--version` | Prints the engine version. |

Output:

| Line | Meaning |
|------|---------|
| `architecture clean (…)` | The include graph matches the contract. |
| `must not include … (edge not declared)` | An include that no `allow` line permits. |
| `must not depend on … - the layer stack flows one way` | A declared edge that runs against the layer order. |
| `unclassified module: …` | A scanned file in no declared module. |
| `must not include … (forbidden dependency)` | An include of a forbidden path. |
| `include cycle: …` | Files that include each other directly or indirectly. |
| `DIAGRAM DRIFT` | The diagram section no longer matches the rules; run `--diagram`. |
| `HEADER SIZE: …` | A file that reached the line limit. |

Exit codes: `0` clean, `1` violations, `2` the contract or the invocation has an error (an
unknown or duplicate knob, an edge to an undeclared module, a missing `arch` block), `77`
nothing to scan.

ctest registers the same command as `test_arch` (label `analysis`) in every checkout; the
CI lint job runs it too. The engine is vendored, so no per-user installation is needed.

### check_docs_refs.py

The documentation-reference check, the same vendored engine in every repository of the family.
It reads every tracked Markdown file and reports a relative link whose target resolves to no
file; with `--strict` a backticked, path-like token that names no tracked file is a finding as
well. The truth is the clean checkout (`git ls-files`); the settings are in
`.check-docs-refs.toml` at the repository root.

```powershell
python tools/check_docs_refs.py . --strict
python tools/check_docs_refs.py . --local      # accept generated artifacts in the working tree
```

Output: one line per finding, then `checked <n> documents, <n> findings, <n> warnings`.

Exit codes: `0` clean, `2` findings, `1` usage or I/O error. ctest registers the same command as
`test_docs_refs` (label `analysis`) in every checkout; the CI lint job runs it too.

### check_dead.py

Its CPU receipts run as `tools/test_check_dead.py` (`test_check_dead`, label `analysis`,
always registered): synthetic trees including a case-sensitive filesystem simulation, since a
scanner that lowercases paths must still open files by their exact on-disk case.

The dead-code check. It looks for three kinds of findings:

| Check | Finding |
|-------|---------|
| `orphan-headers` | A header that no other scanned file includes. |
| `never-compiled` | A source file that is neither in the newest compile database below the repository nor mentioned by name in a CMake file. |
| `fetchcontent` | A `FetchContent_Declare` whose name no `FetchContent_MakeAvailable` or `FetchContent_Populate` uses. |

```powershell
python tools/check_dead.py --family ..
```

| Argument | Effect |
|----------|--------|
| `--repo DIR` | Repository to check. Default: the directory that contains `tools/`. |
| `--family DIR` | Directory with the sibling repositories. A header that nobody includes in this repository is reported as consumed when a sibling includes it. ctest passes the parent directory of the repository. |
| `--report` | Also prints the scanned roots, the file counts and the compile database in use. |
| `--version` | Prints the engine version. |

Output: one `PASS` or `FAIL` line per check with the number of findings, followed by one line
per finding, and a final `check_dead: clean` or `check_dead: <n> finding(s)`. Rescued headers
appear as `info cross-repo consumer: …`.

Exit codes: `0` clean, `1` findings, `77` nothing to scan.

A finding needs a decision before anything is deleted: real dead code is removed; a justified
case gets a line in `tools/check_dead.exceptions`:

```text
<check> <path or name> <reason>
```

### check_seams.py

The seam gate (the same file in every repository of the family). A seam is an interface two
parts of the family agree on; the gate turns the major seams (Harmonia's architecture plan,
"Architecture seams") into include rules, so a seam is checked on every build instead of
remembered. The rules live in the per-repository contract `tools/check_seams.toml` as
`[[seam]]` tables (`name`, `scope`, `forbidden`, `allowed`, `permitted`); nothing is
per-repository in the script. In this repository two rules hold. The first is seam 1 (the scene description interface): a renderer consumes the engine's types and includes no header of the description
library (`aether/`), in the sources and in the tests alike - the description's types reach
Hyperion through Harmonia's headers. `ARCHITECTURE.md` states the same rule as
`forbidden: aether` for `src/`. There is no allow-list entry: a file of the description is read
through the engine's reader port (`harmonia::scene_reader`, `tests/integration/test_capture_haze.cpp`
for example), never through a parser of the description library. The second is seam 2 (the render interface): the engine's window host
header is included by `src/demo/Application.hpp` only - the application class that subclasses it; every other file is driven through `IRenderer` and `ISessionClient`, and the entry
point builds `harmonia::app::AppConfig` and hands it to the application.

```powershell
python tools/check_seams.py --repo .
python tools/test_check_seams.py
```

| Line | Meaning |
|------|---------|
| `info  seam <name>: <n> files in scope` | The rule and the number of files it reads. |
| `seam  <name>: <file>:<line>: #include "<path>"` | A finding: the file, its line and the include that breaks the rule. |
| `check_seams: clean (<n> files, <n> rule(s))` | Every scanned file satisfies every rule. |
| `check_seams: <n> finding(s) - …` | The run fails; fix the includer or move the code behind the seam. |

Exit codes: `0` clean, `1` findings or a broken contract, `77` no contract or nothing scanned.
`ctest` registers the script as `test_seams` and its receipts as `test_check_seams` (label
`analysis`) in every checkout; the CI lint job runs the same command.

### check_tidy.py

Runs clang-tidy over every project translation unit listed in the compile database, in
parallel, and classifies the findings by the categories configured in `.clang-tidy`: the checks
`clang-diagnostic-*`, `clang-analyzer-*` and `bugprone-*` fail the run; `modernize-*`,
`performance-*` and `portability-*` are listed only. Translation units below `build/`,
`_deps/` and third-party directories are skipped.

```powershell
python tools/check_tidy.py [--db PATH] [--jobs N]
```

| Argument | Effect |
|----------|--------|
| `--db PATH` | Compile database. Default: `build/compile_commands.json`. |
| `--jobs N` | Parallel clang-tidy processes. Default: `min(CPU count minus 2, HARMONIA_CPU_THREADS)`, the family's CPU headroom cap (half of the logical CPUs, at most 8; `HARMONIA_CPU_THREADS` overrides it with a whole number between 1 and 1024), so the lane leaves half of a shared machine to other work. |

clang-tidy is resolved from the newest Visual Studio installation (through `vswhere`), with a
fixed fallback path for the Visual Studio LLVM component; the script passes the clang-cl
driver mode. If neither location holds `clang-tidy`, it exits with `77`.

Output: a progress line every ten translation units, the list of report-only findings (the ten
most frequent checks), and then either `clang-tidy clean (…)` or `ERROR-CATEGORY FINDINGS (n)`
with one line per finding and the path of the full log (`clang_tidy.log` next to the compile
database).

Exit codes: `0` clean, `1` findings of an error category, `77` clang-tidy or the compile
database is missing (ctest then reports `test_tidy` as skipped).

### coverage.py

Builds an instrumented copy of the project, runs the test suites with profiling enabled, and
prints the coverage report of `src/`. It needs a Clang toolchain with `llvm-profdata` and
`llvm-cov`; the tools are looked up next to the coverage build's compiler first and then on
the search path.

```powershell
python tools/coverage.py
```

| Argument | Effect |
|----------|--------|
| `--build DIR` | Coverage build directory. Default: `build/coverage`. |
| `--skip-build` | Skip configure and build; only run the suites and the report. |
| `--show` | Print annotated sources (`llvm-cov show`) instead of the summary (`llvm-cov report`). |

The script configures the coverage build with `-DHYPERION_COVERAGE=ON` and, when a main build
directory `build/` exists, copies its generator, compiler and toolchain settings so that both
builds use the same dependencies. It then builds, runs `ctest -LE analysis` with
`LLVM_PROFILE_FILE` set, merges the profiles and prints the report for every test executable
that ctest lists.

Exit codes: `0` report produced, `1` a suite or the coverage run failed, `77` `llvm-profdata` or
`llvm-cov` not found, `2` argument error.

The test suites need a GPU; coverage is therefore a local activity and not part of CI.

### check_mermaid.mjs

The diagram gate. `tools/mermaid/` pins Mermaid 13 (`package.json`, `package-lock.json`); install
it once with `npm ci` in that directory. The script parses and renders every Mermaid block of
the tracked Markdown files of the repository with Mermaid v13 and the grid layout, so a diagram
that does not render fails before it is pushed.

```text
node tools/mermaid/check_mermaid.mjs ..            # the whole repository
node tools/mermaid/check_mermaid.mjs .. --only=<file:line substring>   # a subset
node tools/mermaid/check_mermaid.mjs .. --svg=<dir>                   # also write the rendered SVGs
```

Output: one line per block (`OK` or `FAIL` with the parser message and the block's file and line),
then the counts. Exit codes: 0 clean, 1 a block failed, 2 usage or an unclosed fence. The CI lint
job runs it as the step "Mermaid diagrams (v13)"; ctest registers it as `test_mermaid` (label
`analysis`) where Node and the install exist.

## generate_gallery.ps1

Renders the 30 scenes of the README gallery, one after the other.

```powershell
.\tools\generate_gallery.ps1 [-Renderer path\to\hyperion.exe] [-OutputDir screenshots] [-Spp 64] [-Width 1280] [-Height 720]
```

Each scene is rendered headless with `--scene <name> --spp <n> --width <w> --height <h> --output <OutputDir>\<name>.png`; a `.png` output path writes the PNG only. The script prints `[i/total] <name> ...` for every scene with the first two lines of the renderer's output that contain `Saved` or `ERROR`, warns when a scene exits with a non-zero code, and ends with `Gallery complete: 30 scenes -> <OutputDir>`.

The tracked gallery is compared byte for byte: when nothing in the rendering path changed, a regeneration reproduces the tracked PNGs exactly (compare with `git status`). The full gallery saturates the GPU; no other GPU job runs at the same time.

## check_exr.cpp

The source of a small OpenEXR inspector, compiled by hand when needed and not part of the CMake build (it is listed in `tools/check_dead.exceptions` for this reason). It needs the OpenEXR and Imath headers.

```text
check_exr <file.exr>
```

It prints the image size and the number of NaN, infinite and negative values, and the largest finite value. Without an argument it opens `meadow_2_4k.exr` from the `assets` subdirectory of the working directory (the literal default of `tools/check_exr.cpp`); the tool knows nothing about `HYPERION_ASSETS_DIR`, so run it inside an Aether checkout, for example the `build/_deps/aether-src/` clone of a Hyperion build, or pass the full path of the file.
