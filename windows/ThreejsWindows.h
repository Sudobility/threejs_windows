// @sudobility/threejs_windows — the native half.
//
// WebGPU on React Native Windows: react-native-webgpu's C++ (its JSI bindings
// of the whole WebGPU API) on Google's Dawn, Direct3D 12, presenting into a
// Fabric Composition view. It registers the two native pieces
// react-native-webgpu's JavaScript looks for, under the same names:
//
//   WebGPUModule  (WebGPUModule.h)  installs navigator.gpu and RNWebGPU
//   WebGPUView    (WebGPUView.cpp)  the view <Canvas> renders
//
// so react-native-webgpu, and three.js's WebGPURenderer on top of it, run on
// Windows with no change to their JavaScript.
//
// A consumer imports windows/ThreejsWindows.targets into its React Native
// Windows (Composition) app project and, in its IReactPackageProvider:
//
//   AddAttributedModules(packageBuilder, true);   // picks up WebGPUModule
//   ThreejsWindows::RegisterThreejsWindows(packageBuilder);
//
// See README.md for the project-file lines.
#pragma once

#include <winrt/Microsoft.ReactNative.h>

namespace ThreejsWindows {

void RegisterThreejsWindows(
    winrt::Microsoft::ReactNative::IReactPackageBuilder const &packageBuilder) noexcept;

/** Registers the WebGPUView component only (RegisterThreejsWindows calls it). */
void RegisterWebGPUView(
    winrt::Microsoft::ReactNative::IReactPackageBuilder const &packageBuilder) noexcept;

} // namespace ThreejsWindows
