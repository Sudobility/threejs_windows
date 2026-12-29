import { spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { readFileSync, readdirSync, statSync } from 'node:fs';
import { dirname, join, relative, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

import { describe, expect, it } from 'vitest';

import {
  DAWN_RELEASE,
  NATIVE_MODULE_NAME,
  NATIVE_VIEW_NAME,
  RNWGPU_OVERRIDES,
  RNWGPU_REPLACED,
  RNWGPU_VERSION,
  dawnAssetUrl,
} from './core.ts';

// The native half cannot be compiled on a Mac. These tests hold it to the
// pins in core.ts and to the react-native-webgpu it is built against, so an
// upgrade that would break the Windows build fails here first.

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const windowsDir = join(root, 'windows');
const upstream = join(root, 'node_modules', 'react-native-webgpu');
const upstreamCpp = join(upstream, 'cpp');

const read = (...parts: string[]) => readFileSync(join(...parts), 'utf8');
const sha256 = (text: string) =>
  createHash('sha256').update(text).digest('hex');
const targets = read(windowsDir, 'ThreejsWindows.targets');

const property = (name: string): string => {
  const match = new RegExp(`<${name}>([^<]*)</${name}>`).exec(targets);
  if (!match?.[1]) throw new Error(`${name} is not set in the targets`);
  return match[1];
};

const filesUnder = (dir: string, ext: string): string[] =>
  readdirSync(dir).flatMap(name => {
    const path = join(dir, name);
    if (statSync(path).isDirectory()) return filesUnder(path, ext);
    return path.endsWith(ext) ? [path] : [];
  });

describe('pins', () => {
  it('react-native-webgpu is the pinned version', () => {
    const pkg = JSON.parse(read(upstream, 'package.json')) as {
      version: string;
    };
    expect(pkg.version).toBe(RNWGPU_VERSION);
    expect(property('ThreejsWindowsRNWebGPUVersion')).toBe(RNWGPU_VERSION);

    const own = JSON.parse(read(root, 'package.json')) as {
      peerDependencies: Record<string, string>;
      devDependencies: Record<string, string>;
    };
    expect(own.peerDependencies['react-native-webgpu']).toBe(RNWGPU_VERSION);
    expect(own.devDependencies['react-native-webgpu']).toBe(RNWGPU_VERSION);
  });

  it('the upstream files have the pinned hashes', () => {
    for (const { path, upstreamSha256 } of [
      ...RNWGPU_OVERRIDES,
      ...RNWGPU_REPLACED,
    ]) {
      expect(sha256(read(upstreamCpp, path)), path).toBe(upstreamSha256);
    }
  });

  it('the targets carry the same upstream hashes', () => {
    const byPath: Record<string, string> = {
      'rnwgpu/WebGPURuntime.cpp': 'ThreejsWindowsWebGPURuntimeSha256',
      'rnwgpu/api/GPU.cpp': 'ThreejsWindowsGPUSha256',
      'rnwgpu/DawnBlobCache.cpp': 'ThreejsWindowsDawnBlobCacheSha256',
    };
    const pinned = [...RNWGPU_OVERRIDES, ...RNWGPU_REPLACED];
    expect(pinned.map(p => p.path).sort()).toEqual(Object.keys(byPath).sort());
    for (const { path, upstreamSha256 } of pinned) {
      const name = byPath[path];
      expect(name, path).toBeDefined();
      expect(property(name as string), path).toBe(upstreamSha256);
    }
  });

  it('the targets carry the same Dawn release', () => {
    expect(property('ThreejsWindowsDawnTag')).toBe(DAWN_RELEASE.tag);
    expect(property('ThreejsWindowsDawnCommit')).toBe(DAWN_RELEASE.commit);
    expect(property('ThreejsWindowsDawnReleaseSha256')).toBe(
      DAWN_RELEASE.release.sha256
    );
    expect(property('ThreejsWindowsDawnDebugSha256')).toBe(
      DAWN_RELEASE.debug.sha256
    );
    for (const asset of [DAWN_RELEASE.release, DAWN_RELEASE.debug]) {
      expect(asset.name).toContain(DAWN_RELEASE.commit);
      expect(asset.sha256).toMatch(/^[0-9a-f]{64}$/);
    }
    // The targets build the asset name from the commit and the flavour.
    expect(property('ThreejsWindowsDawnAsset')).toBe(
      'Dawn-$(ThreejsWindowsDawnCommit)-windows-latest-$(ThreejsWindowsDawnFlavor).tar.gz'
    );
    expect(DAWN_RELEASE.release.name).toBe(
      `Dawn-${DAWN_RELEASE.commit}-windows-latest-Release.tar.gz`
    );
    expect(DAWN_RELEASE.debug.name).toBe(
      `Dawn-${DAWN_RELEASE.commit}-windows-latest-Debug.tar.gz`
    );
  });

  it('builds the release download URL', () => {
    expect(dawnAssetUrl(DAWN_RELEASE.release)).toBe(
      `https://github.com/google/dawn/releases/download/${DAWN_RELEASE.tag}/${DAWN_RELEASE.release.name}`
    );
  });
});

describe('patched copies', () => {
  it('windows/rnwgpu matches upstream plus the patches', () => {
    const run = spawnSync(
      process.execPath,
      [join(root, 'scripts', 'sync-rnwgpu.mjs'), '--check'],
      { encoding: 'utf8' }
    );
    expect(run.stderr).toBe('');
    expect(run.status).toBe(0);
  });

  it('the copies select the Windows surface and Direct3D 12', () => {
    const runtime = read(windowsDir, 'rnwgpu', 'WebGPURuntime.cpp');
    expect(runtime).toContain(
      'wgpu::SurfaceDescriptorFromWindowsWinUISwapChainPanel source;'
    );
    expect(runtime).toMatch(/#ifndef _WIN32\n#include <dlfcn.h>\n#endif/);
    const gpu = read(windowsDir, 'rnwgpu', 'api', 'GPU.cpp');
    expect(gpu).toContain('wgpu::BackendType::D3D12');
  });
});

describe('native build', () => {
  it('compiles what Android compiles, less the replaced files', () => {
    const cmake = read(upstream, 'android', 'CMakeLists.txt');
    const android = [...cmake.matchAll(/\.\.\/cpp\/(\S+\.cpp)/g)]
      .map(m => m[1] as string)
      .sort();
    // The targets glob rnwgpu/** and jsi/**.
    const globbed = [
      ...filesUnder(join(upstreamCpp, 'rnwgpu'), '.cpp'),
      ...filesUnder(join(upstreamCpp, 'jsi'), '.cpp'),
    ]
      .map(p => relative(upstreamCpp, p).split('\\').join('/'))
      .sort();
    expect(globbed).toEqual(android);

    for (const { path } of [...RNWGPU_OVERRIDES, ...RNWGPU_REPLACED]) {
      expect(targets).toContain(
        `$(ThreejsWindowsRNWebGPUCppDir)${path.split('/').join('\\')}`
      );
    }
  });

  it('lists every source file of windows/', () => {
    const own = readdirSync(windowsDir).filter(
      f => f.endsWith('.cpp') || f.endsWith('.h')
    );
    for (const file of own) {
      expect(targets, file).toContain(`$(ThreejsWindowsDir)${file}`);
    }
  });

  it('overrides every pure virtual of PlatformContext', () => {
    const header = read(upstreamCpp, 'rnwgpu', 'PlatformContext.h').replace(
      /\/\/.*$/gm,
      ''
    );
    // Only the class itself: IVideoPlayer, in the same header, has pure
    // virtuals of its own.
    const start = header.indexOf('class PlatformContext {');
    expect(start).toBeGreaterThan(-1);
    const upstreamHeader = header
      .slice(start, header.indexOf('\n};', start))
      .replace(/\s+/g, ' ');
    const pure = [
      ...upstreamHeader.matchAll(
        // The name right before a parameter list (one level of nested
        // parentheses, for std::function<void(...)> parameters) and `= 0`.
        /(\w+)\s*\((?:[^()]|\([^()]*\))*\)\s*=\s*0;/g
      ),
    ].map(m => m[1] as string);
    expect(pure.length).toBeGreaterThan(5);
    const ours = read(windowsDir, 'WindowsPlatformContext.h').replace(
      /\s+/g,
      ' '
    );
    const source = read(windowsDir, 'WindowsPlatformContext.cpp');
    for (const name of pure) {
      expect(ours, name).toMatch(new RegExp(`\\b${name}\\([^;]*\\) override;`));
      expect(source, name).toContain(`WindowsPlatformContext::${name}(`);
    }
  });

  it('defines every function of DawnBlobCache.h', () => {
    const header = read(upstreamCpp, 'rnwgpu', 'DawnBlobCache.h');
    const names = [...header.matchAll(/static \S+ (\w+)\(/g)].map(
      m => m[1] as string
    );
    expect(names.length).toBeGreaterThan(0);
    const ours = read(windowsDir, 'DawnBlobCache.cpp');
    for (const name of names) {
      expect(ours, name).toContain(`DawnBlobCache::${name}(`);
    }
  });
});

describe('Windows headers', () => {
  // minwindef.h (via <windows.h>) defines IN and OUT as empty macros, which
  // breaks rnwgpu/api/Convertors.h's `template <typename OUT, typename IN>`.
  // A file that includes both must include react-native-webgpu's first.
  const rnwgpuHeaders = new Set(
    filesUnder(join(upstreamCpp, 'rnwgpu'), '.h').map(p => p.split('/').pop())
  );
  const own = readdirSync(windowsDir).filter(f => f.endsWith('.cpp'));

  it.each(own)('%s includes react-native-webgpu before <windows.h>', file => {
    const includes = [
      ...read(windowsDir, file).matchAll(/^#include [<"]([^>"]+)[>"]/gm),
    ].map(m => m[1] as string);
    const windows = includes.findIndex(i =>
      /^(windows|minwindef|shlobj)\.h$/.test(i)
    );
    if (windows === -1) return;
    const after = includes
      .slice(windows + 1)
      .filter(i => rnwgpuHeaders.has(i.split('/').pop()));
    expect(after, `${file}: ${after.join(', ')}`).toEqual([]);
  });

  it('declares IUnknown before C++/WinRT in the view', () => {
    const includes = [
      ...read(windowsDir, 'WebGPUView.cpp').matchAll(
        /^#include [<"]([^>"]+)[>"]/gm
      ),
    ].map(m => m[1] as string);
    const unknwn = includes.indexOf('unknwn.h');
    const firstWinrt = includes.findIndex(
      i => i.startsWith('winrt/') || i === 'ThreejsWindows.h'
    );
    expect(unknwn).toBeGreaterThan(-1);
    expect(unknwn).toBeLessThan(firstWinrt);
  });

  it('defines the free functions upstream leaves to each platform', () => {
    // Declared in NativeBufferViewRegistry.h, defined only for Android in
    // cpp/ and in apple/: Windows must link its own.
    expect(read(upstreamCpp, 'rnwgpu', 'NativeBufferViewRegistry.h')).toContain(
      'void waitForSharedFence('
    );
    expect(read(windowsDir, 'SharedFence.cpp')).toMatch(
      /void waitForSharedFence\(/
    );
  });
});

describe('names react-native-webgpu looks for', () => {
  it('registers the module under react-native-webgpu’s name', () => {
    const spec = read(upstream, 'src', 'NativeWebGPUModule.ts');
    expect(spec).toContain(`getEnforcing<Spec>("${NATIVE_MODULE_NAME}")`);
    expect(spec).toMatch(/install: \(\) => boolean;/);
    const module = read(windowsDir, 'WebGPUModule.h');
    expect(module).toContain(
      `REACT_MODULE(WebGPUModule, L"${NATIVE_MODULE_NAME}")`
    );
    expect(module).toContain('REACT_SYNC_METHOD(install)');
  });

  it('registers the view under react-native-webgpu’s name, with contextId', () => {
    const spec = read(upstream, 'src', 'WebGPUViewNativeComponent.ts');
    expect(spec).toContain(
      `codegenNativeComponent<NativeProps>("${NATIVE_VIEW_NAME}")`
    );
    expect(spec).toMatch(/contextId: CodegenTypes\.Int32;/);
    const view = read(windowsDir, 'WebGPUView.cpp');
    expect(view).toContain(`L"${NATIVE_VIEW_NAME}"`);
    expect(view).toContain('REACT_FIELD(contextId)');
  });

  it('declares the swap-chain panel interface Dawn queries for', () => {
    // src/dawn/native/d3d/SwapChainD3D.cpp: IWinUISwapChainPanelNative.
    expect(read(windowsDir, 'SwapChainPanel.h')).toContain(
      '__declspec(uuid("63aad0b8-7c24-40ff-85a8-640d944cc325"))'
    );
  });
});
