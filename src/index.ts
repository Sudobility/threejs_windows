/**
 * @sudobility/threejs_windows — WebGPU on React Native Windows.
 *
 * The JavaScript surface is react-native-webgpu's, re-exported: on Windows
 * this package's native half registers the `WebGPUModule` and `WebGPUView`
 * that react-native-webgpu's `Canvas` and `navigator.gpu` look for, so the
 * same code (and three.js's `WebGPURenderer` on top of it) runs on iOS,
 * Android, macOS and Windows. The pins the native half is built from are in
 * `./core`.
 */
export * from './core.ts';
export * from 'react-native-webgpu';
