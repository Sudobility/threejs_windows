/**
 * What the native half of @sudobility/threejs_windows is built from.
 *
 * This file is the one source of truth for the pins. The native build reads
 * the same values from `windows/ThreejsWindows.targets` and
 * `windows/FetchDawn.ps1`, and `scripts/sync-rnwgpu.mjs` reads them from
 * here; `core.test.ts` fails when any of them disagrees.
 *
 * It must not import React Native: it is the entry for tests and scripts.
 */

/**
 * The react-native-webgpu release whose C++ (`cpp/`) the Windows build
 * compiles. Its JavaScript runs unchanged; two of its C++ files are replaced
 * by patched copies (see {@link RNWGPU_OVERRIDES}).
 */
export const RNWGPU_VERSION = '0.30.0';

/**
 * The Dawn commit react-native-webgpu 0.30.0 compiles against (its
 * `binaries.json`: binaries 158.1.0, Skia m158a). Google publishes no Windows
 * build of it, so the build uses {@link DAWN_RELEASE}, 15 commits later,
 * whose `webgpu.h` and `webgpu_cpp.h` are byte-identical to the headers
 * react-native-webgpu ships in `cpp/dawn/include` once line endings are
 * normalised. Its `dawn/native/DawnNative.h` only adds one function.
 */
export const RNWGPU_DAWN_COMMIT = '1716e88cc9e58398fab5d4473f7f2e858667b677';

export interface DawnAsset {
  /** File name of the release asset. */
  readonly name: string;
  /** Size in bytes, as GitHub reports it. */
  readonly size: number;
  /** Lower-case hex SHA-256 of the archive. */
  readonly sha256: string;
}

export interface DawnRelease {
  /** The GitHub release tag on google/dawn. */
  readonly tag: string;
  /** The Dawn commit the release was built from. */
  readonly commit: string;
  /** Release build: static, /MD (msvcrt), x64. */
  readonly release: DawnAsset;
  /** Debug build: static, /MDd, x64. */
  readonly debug: DawnAsset;
}

/**
 * Google's own Windows build of Dawn: a static monolithic `webgpu_dawn.lib`
 * with the D3D12, D3D11 and Vulkan backends and the Windows UI surfaces
 * (`DAWN_USE_WINDOWS_UI`). x64 only; there is no ARM64 build.
 *
 * The archives are 119 MB and 326 MB (the library inside is 631 MB), far past
 * what a package should carry, so the first Windows build downloads the one
 * it needs and checks it against these hashes.
 */
export const DAWN_RELEASE: DawnRelease = {
  tag: 'v20261026.205545',
  commit: '5fbd545292cb7a4a9a275e322abec6007ffe2ae8',
  release: {
    name: 'Dawn-5fbd545292cb7a4a9a275e322abec6007ffe2ae8-windows-latest-Release.tar.gz',
    size: 119154876,
    sha256: 'e6814ae86f7ca704903532004839cb4d46429d93647597fc1cefaa98820a46d7',
  },
  debug: {
    name: 'Dawn-5fbd545292cb7a4a9a275e322abec6007ffe2ae8-windows-latest-Debug.tar.gz',
    size: 326277833,
    sha256: '7d01f740349f74d235f7f88db68315bb3db5e9158cf8b16f4e3a8fced6bcc6d2',
  },
};

/** Where a release asset is downloaded from. */
export const dawnAssetUrl = (asset: DawnAsset): string =>
  `https://github.com/google/dawn/releases/download/${DAWN_RELEASE.tag}/${asset.name}`;

export interface RnwgpuOverride {
  /** Path under react-native-webgpu's `cpp/`. */
  readonly path: string;
  /** SHA-256 of the upstream file the patched copy was made from. */
  readonly upstreamSha256: string;
}

/**
 * The react-native-webgpu C++ files the Windows build replaces with patched
 * copies in `windows/rnwgpu/`, made by `scripts/sync-rnwgpu.mjs`:
 *
 * - `rnwgpu/WebGPURuntime.cpp` creates surfaces for Android and Metal only,
 *   and looks up react-native-skia with `dlsym`. The copy adds a Windows
 *   (WinUI SwapChainPanel) surface and skips the lookup.
 * - `rnwgpu/api/GPU.cpp` asks for the Vulkan backend on every platform but
 *   Apple. Vulkan cannot present to a Composition swap chain, so the copy
 *   asks for Direct3D 12 on Windows.
 *
 * The native build refuses to compile when the installed upstream file no
 * longer has this hash: a react-native-webgpu upgrade means running
 * `bun run sync:rnwgpu` and updating the hashes here.
 */
export const RNWGPU_OVERRIDES: readonly RnwgpuOverride[] = [
  {
    path: 'rnwgpu/WebGPURuntime.cpp',
    upstreamSha256:
      'ae68987b41e4998d17f0250fec3f8dba2014a480cf3606510b683dec86b85544',
  },
  {
    path: 'rnwgpu/api/GPU.cpp',
    upstreamSha256:
      'd212143a9e3ba738db40a9c695aff9dd0bdddaea732e17a25bfd1a022caf139e',
  },
];

/**
 * react-native-webgpu C++ files the Windows build does not compile at all,
 * each with a Windows implementation of the same header in `windows/`. The
 * hash pins the upstream file the replacement was written against.
 *
 * - `rnwgpu/DawnBlobCache.cpp` keeps Dawn's pipeline cache on disk with
 *   POSIX calls (`stat`, `mkdir`, `getpid`). `windows/DawnBlobCache.cpp` is
 *   the same cache (limits, entry format, tidying, background writer) on
 *   `std::filesystem`, kept in `%LOCALAPPDATA%\<app>\webgpu-dawn`.
 */
export const RNWGPU_REPLACED: readonly RnwgpuOverride[] = [
  {
    path: 'rnwgpu/DawnBlobCache.cpp',
    upstreamSha256:
      '2380828f1fe4c866dd8baed16dd138a6677d20fb83c649a79398a7b6fd6922e1',
  },
];

/**
 * The names the native half registers. They are react-native-webgpu's own,
 * so its `Canvas` and `navigator.gpu` find them on Windows with no change to
 * its JavaScript.
 */
export const NATIVE_MODULE_NAME = 'WebGPUModule';
export const NATIVE_VIEW_NAME = 'WebGPUView';
