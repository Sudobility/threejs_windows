# threejs_windows

> **Git policy — never auto-commit or auto-push.** Leave work in the working tree.
> Run `git commit`, `git push`, `gh pr create`, or `scripts/push_all.sh` **only when the
> user explicitly asks in that turn**. Approval for an earlier change does not carry
> forward. Stay on `main`; do not create feature branches.

WebGPU on React Native Windows: react-native-webgpu's C++ on Google's Dawn
(Direct3D 12), presenting into a Fabric Composition view, registered under
react-native-webgpu's own native names so its JavaScript and three.js's
`WebGPURenderer` run unchanged. The Windows route of `@sudobility/ui/threed`
(`sudobility/plans/ui.md`, decision 16). See README.md.

## Commands

- `bun run verify` — format, typecheck, lint, tests, build. Before any push.
- `bun run test:unit` — vitest, node environment.
- `bun run sync:rnwgpu` — regenerate `windows/rnwgpu/` from the installed
  react-native-webgpu; `--check` mode runs in the tests.

## Rules

- **`src/core.ts` holds every pin** (react-native-webgpu version, upstream file
  hashes, the Dawn release and archive hashes). `windows/ThreejsWindows.targets`
  repeats them for MSBuild; `core.test.ts` fails when they disagree. Change both.
- **Never edit `windows/rnwgpu/`.** It is generated: change the patches in
  `scripts/sync-rnwgpu.mjs` and run `bun run sync:rnwgpu`. Each patch replaces
  one anchor that must occur exactly once upstream.
- **react-native-webgpu is pinned exactly** (peer and dev). The patched copies
  and `windows/DawnBlobCache.cpp` are only valid for the pinned upstream files;
  the targets refuse to build when the installed hashes differ.
- **Keep react-native-webgpu's native names.** The module is `WebGPUModule`
  with a sync `install()`; the view is `WebGPUView` with `contextId`. Its JS
  finds them by name; the tests read its specs to check.
- **Composition objects only on the UI thread.** Dawn calls
  `SwapChainPanel::SetSwapChain` from whichever thread configures the canvas;
  the view posts to `UIDispatcher` before touching its visual.
- **The registry owns one reference to the panel**, released through the
  releaser passed to `SurfaceRegistry::attachSurface`, as Apple's `MetalView`
  does with its layer.
- **None of the native code can be compiled on a Mac.** Follow the patterns of
  `windows_canvas_rn` (`LineScene.cpp`) and React Native Windows' own sources
  (`Microsoft.ReactNative/Fabric/Composition/`); check an API there before
  assuming it. Clangd errors on `windows/` here are expected.
- **Include react-native-webgpu's headers before `<windows.h>`**, and
  `<unknwn.h>` before any C++/WinRT header (tests enforce both): minwindef.h's
  empty `IN`/`OUT` macros break `rnwgpu/api/Convertors.h`, and C++/WinRT only
  supports the classic COM panel interface when IUnknown comes first.
- **Unmount keeps the registry entry** (`switchToOffscreen`); only destroy
  or a new `contextId` removes it. The JS context holds the entry.
- **Dawn is downloaded, never committed or published** (`windows/dawn/` is
  ignored and excluded from `files`). x64 only.

## Gotchas

- Library, not an app: no screens or navigation here.
- Published to GitHub Packages (`.npmrc`, `publish-target: github`).
- `src/core.ts` must not import React Native: tests and
  `scripts/sync-rnwgpu.mjs` (Node 22+ strips its types) import it.
- Google's Windows Dawn headers have CRLF line endings; compare them with
  `diff --strip-trailing-cr`.
