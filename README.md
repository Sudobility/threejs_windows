# @sudobility/threejs_windows

WebGPU for React Native Windows. It runs
[react-native-webgpu](https://github.com/wcandillon/react-native-webgpu)'s C++
(its JSI bindings of the whole WebGPU API) on Google's
[Dawn](https://dawn.googlesource.com/dawn) with Direct3D 12, and presents it
in a Fabric Composition view. That is enough for react-native-webgpu's
`<Canvas>`, `navigator.gpu`, and three.js's `WebGPURenderer` on top of them,
to run on Windows with the same JavaScript as on iOS, Android and macOS.

It is the Windows route of the `@sudobility/ui/threed` plan
(`sudobility/plans/ui.md`, decision 16).

## Use

```tsx
// The same code on every platform: the package re-exports react-native-webgpu.
import { Canvas, useCanvasRef } from '@sudobility/threejs_windows';
```

or keep importing `react-native-webgpu` directly; on Windows this package
supplies its native half.

| Works | Not on Windows (throws or reports an error) |
| --- | --- |
| The WebGPU API (adapters, devices, buffers, textures, pipelines, compute, render passes, queries) | `createImageBitmap(Blob)`: pass bytes instead (`await blob.arrayBuffer()`) |
| `<Canvas>`, `getContext('webgpu')`, `configure`, presenting | `drawElementImageToTexture` (view snapshots) |
| `createImageBitmap` from bytes (WIC: PNG, JPEG, BMP, GIF, TIFF, ICO, installed codecs) | Video frames, video players, native buffers, shared texture memory, shared fences |
| `requestAnimationFrame` paced by the compositor, and Dawn's pipeline cache on disk (`%LOCALAPPDATA%\<app>\webgpu-dawn`) | |

Windows x64 only: Google publishes no ARM64 build of Dawn.

Shaders compile with the system's FXC (`d3dcompiler_47.dll`) unless the app
ships DXC (`dxcompiler.dll`, `dxil.dll`) next to its executable, in which
case Dawn prefers it. Dawn's archive contains no DLLs.

## Windows setup

Add both packages to the app:

```sh
bun add @sudobility/threejs_windows react-native-webgpu@0.30.0
```

Import the MSBuild targets into the app's `.vcxproj`, after the C++ targets.
They add react-native-webgpu's and this package's sources with their include
paths, and link Dawn:

```xml
<PropertyGroup>
  <ThreejsWindowsDir>$(MSBuildThisFileDirectory)..\..\node_modules\@sudobility\threejs_windows\windows\</ThreejsWindowsDir>
</PropertyGroup>
<!-- after the C++ targets import -->
<Import Project="$(ThreejsWindowsDir)ThreejsWindows.targets" />
```

and register it in the app's `IReactPackageProvider`:

```cpp
#include "ThreejsWindows.h"

void CreatePackage(IReactPackageBuilder const &packageBuilder) noexcept {
  AddAttributedModules(packageBuilder, true); // picks up WebGPUModule
  ThreejsWindows::RegisterThreejsWindows(packageBuilder);
}
```

The first build of each configuration downloads Dawn (119 MB for Release,
326 MB for Debug; about 900 MB unpacked) from Google's GitHub release into
`%LOCALAPPDATA%\threejs_windows\dawn\`, checks its SHA-256, and reuses it
from then on. Set `ThreejsWindowsDawnCacheDir` to put it elsewhere (a CI
cache, for example).

## How it works

- **Module.** `WebGPUModule` (`windows/WebGPUModule.cpp`) has
  react-native-webgpu's module name. Its `install()` builds
  react-native-webgpu's `RNWebGPUManager` on the JS runtime with a Windows
  `PlatformContext`, exactly as the iOS and Android modules do.
- **View.** `WebGPUView` (`windows/WebGPUView.cpp`) has react-native-webgpu's
  view name and reads its `contextId`. The view is a `SpriteVisual`.
- **Surface.** Dawn cannot target a Composition visual, but it can target a
  WinUI `SwapChainPanel`, and of the panel it uses one method:
  `ISwapChainPanelNative::SetSwapChain`. `windows/SwapChainPanel.h` is that
  interface and nothing more. Dawn creates a swap chain for composition and
  hands it over; the view wraps it with `ICompositorInterop` and paints its
  visual with it.
- **react-native-webgpu's C++** is compiled from the installed package, with
  three files replaced:
  - `rnwgpu/WebGPURuntime.cpp` and `rnwgpu/api/GPU.cpp` are patched copies in
    `windows/rnwgpu/`, made by `scripts/sync-rnwgpu.mjs`. They add the Windows
    surface and choose Direct3D 12 (upstream asks for Vulkan on every
    non-Apple platform, which cannot present to a composition swap chain).
  - `rnwgpu/DawnBlobCache.cpp` is POSIX-only; `windows/DawnBlobCache.cpp`
    implements its header with `std::filesystem`: the same cache, limits and
    entry format, in `%LOCALAPPDATA%\<app executable>\webgpu-dawn`.
- **Dawn** is Google's `v20261026.205545` Windows build (commit `5fbd545`).
  Its WebGPU headers are byte-identical to those react-native-webgpu 0.30.0
  compiles against (commit `1716e88`, 15 commits earlier).

## Development

```sh
bun install
bun run verify        # format, typecheck, lint, tests, build
bun run sync:rnwgpu   # regenerate windows/rnwgpu/ from react-native-webgpu
```

None of the native code can be built on a Mac. The tests hold it to its
inputs instead: the pins in `src/core.ts` against the targets file, the
upstream file hashes, the patched copies, the source list against
react-native-webgpu's Android build, the `PlatformContext` overrides, and the
names react-native-webgpu's JavaScript looks up.

### Upgrading react-native-webgpu

1. Bump `react-native-webgpu` in `package.json` (peer and dev) and
   `RNWGPU_VERSION` in `src/core.ts`; `bun install`.
2. `bun run sync:rnwgpu`. It fails on a hash or anchor that moved: check the
   patch against the new file and update `RNWGPU_OVERRIDES`.
3. Review the new `DawnBlobCache.h` and `PlatformContext.h` against the Windows
   implementations; update `RNWGPU_REPLACED`.
4. Find the Dawn commit in react-native-webgpu's `binaries.json`, pick the
   first google/dawn release at or after it whose `webgpu.h` and
   `webgpu_cpp.h` match, and update `DAWN_RELEASE` and the targets.
5. `bun run verify`, then build and run an app on Windows.
