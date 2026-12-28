#!/usr/bin/env node
// Makes the patched copies of react-native-webgpu's C++ that the Windows
// build compiles in place of the originals (windows/rnwgpu/), from the
// installed react-native-webgpu.
//
//   node scripts/sync-rnwgpu.mjs           write the copies
//   node scripts/sync-rnwgpu.mjs --check   fail if a copy is out of date
//
// Each patch replaces one anchor that must occur exactly once in the upstream
// file, and the upstream file must have the hash pinned in src/core.ts. A
// react-native-webgpu upgrade therefore fails here, loudly, instead of
// compiling a copy made from another version. To upgrade: bump the version in
// package.json and RNWGPU_VERSION, run this script, fix any anchor it reports,
// and put the new upstream hashes it prints into RNWGPU_OVERRIDES.

import { createHash } from 'node:crypto';
import { existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import process from 'node:process';
import { fileURLToPath } from 'node:url';

import {
  RNWGPU_OVERRIDES,
  RNWGPU_REPLACED,
  RNWGPU_VERSION,
} from '../src/core.ts';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const upstreamRoot = join(root, 'node_modules', 'react-native-webgpu');
const outRoot = join(root, 'windows');
const check = process.argv.includes('--check');

const out = msg => process.stdout.write(`${msg}\n`);
const fail = msg => {
  process.stderr.write(`sync-rnwgpu: ${msg}\n`);
  process.exit(1);
};

/** The patches, by path under react-native-webgpu's cpp/. */
const PATCHES = {
  'rnwgpu/WebGPURuntime.cpp': [
    {
      anchor: '#include <dlfcn.h>\n',
      replacement: '#ifndef _WIN32\n#include <dlfcn.h>\n#endif\n',
    },
    {
      anchor:
        '  void *getter = dlsym(RTLD_DEFAULT, "rnskia_getWGPUInstance");\n',
      replacement: [
        '#ifdef _WIN32',
        '  // threejs_windows: react-native-skia has no Windows build to share an',
        '  // instance with.',
        '  void *getter = nullptr;',
        '#else',
        '  void *getter = dlsym(RTLD_DEFAULT, "rnskia_getWGPUInstance");',
        '#endif',
        '',
      ].join('\n'),
    },
    {
      anchor:
        '  wgpu::SurfaceSourceAndroidNativeWindow source;\n' +
        '  source.window = nativeSurface;\n',
      replacement: [
        '  wgpu::SurfaceSourceAndroidNativeWindow source;',
        '  source.window = nativeSurface;',
        '#elif defined(_WIN32)',
        "  // threejs_windows: nativeSurface is the view's swap-chain panel",
        '  // (windows/SwapChainPanel.h). Dawn creates a swap chain for composition',
        '  // and hands it to the panel, which shows it in the view.',
        '  wgpu::SurfaceDescriptorFromWindowsWinUISwapChainPanel source;',
        '  source.swapChainPanel = nativeSurface;',
        '',
      ].join('\n'),
    },
  ],
  'rnwgpu/api/GPU.cpp': [
    {
      anchor:
        '  constexpr auto kDefaultBackendType = wgpu::BackendType::Metal;\n#else\n',
      replacement: [
        '  constexpr auto kDefaultBackendType = wgpu::BackendType::Metal;',
        '#elif defined(_WIN32)',
        '  // threejs_windows: Vulkan cannot present to a Composition swap chain;',
        "  // Direct3D 12 is the backend Dawn's swap-chain panel surface uses.",
        '  constexpr auto kDefaultBackendType = wgpu::BackendType::D3D12;',
        '#else',
        '',
      ].join('\n'),
    },
  ],
};

const sha256 = text => createHash('sha256').update(text).digest('hex');

const countOf = (text, needle) => text.split(needle).length - 1;

if (!existsSync(upstreamRoot)) {
  fail('react-native-webgpu is not installed; run bun install');
}
const installed = JSON.parse(
  readFileSync(join(upstreamRoot, 'package.json'), 'utf8')
).version;
if (installed !== RNWGPU_VERSION) {
  fail(
    `react-native-webgpu ${installed} is installed, but src/core.ts pins ${RNWGPU_VERSION}`
  );
}

const pinned = new Set(RNWGPU_OVERRIDES.map(o => o.path));
for (const path of Object.keys(PATCHES)) {
  if (!pinned.has(path)) fail(`${path} is patched but not in RNWGPU_OVERRIDES`);
}

// Files replaced outright by a Windows implementation: only their hash is
// checked, so an upgrade that changes them is reviewed by hand.
for (const { path, upstreamSha256 } of RNWGPU_REPLACED) {
  const hash = sha256(readFileSync(join(upstreamRoot, 'cpp', path), 'utf8'));
  if (hash !== upstreamSha256) {
    fail(
      `cpp/${path} has sha256 ${hash}, but src/core.ts pins ${upstreamSha256}. ` +
        'Bring its Windows replacement in windows/ up to date, then update the pin.'
    );
  }
}

let stale = 0;
for (const { path, upstreamSha256 } of RNWGPU_OVERRIDES) {
  const patches = PATCHES[path];
  if (!patches) fail(`${path} is in RNWGPU_OVERRIDES but has no patches`);

  const upstream = readFileSync(join(upstreamRoot, 'cpp', path), 'utf8');
  const hash = sha256(upstream);
  if (hash !== upstreamSha256) {
    fail(
      `cpp/${path} has sha256 ${hash}, but src/core.ts pins ${upstreamSha256}. ` +
        'Check the patches against the new file, then update the pin.'
    );
  }

  let text = upstream;
  for (const { anchor, replacement } of patches) {
    const n = countOf(text, anchor);
    if (n !== 1) {
      fail(
        `cpp/${path}: anchor found ${n} times, expected once:\n${anchor}`
      );
    }
    text = text.replace(anchor, () => replacement);
  }

  const header = [
    `// GENERATED by scripts/sync-rnwgpu.mjs. Do not edit.`,
    `// From react-native-webgpu ${RNWGPU_VERSION} cpp/${path}`,
    `// (sha256 ${upstreamSha256}), patched for Windows.`,
    `// react-native-webgpu is MIT licensed, (c) William Candillon.`,
    '',
  ].join('\n');
  const generated = header + text;

  const target = join(outRoot, path);
  const current = existsSync(target) ? readFileSync(target, 'utf8') : null;
  if (check) {
    if (current !== generated) {
      process.stderr.write(`sync-rnwgpu: windows/${path} is stale\n`);
      stale++;
    }
    continue;
  }
  if (current !== generated) {
    mkdirSync(dirname(target), { recursive: true });
    writeFileSync(target, generated);
    out(`wrote windows/${path}`);
  } else {
    out(`windows/${path} is up to date`);
  }
}

if (stale > 0) fail(`${stale} file(s) stale; run bun run sync:rnwgpu`);
if (check) out('windows/rnwgpu is up to date');
