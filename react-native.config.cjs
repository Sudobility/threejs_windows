// `.cjs`, not `.js`: this package is `"type": "module"`, so a `.js` file here
// is loaded as ESM and its `module.exports` is never seen.
module.exports = {
  dependency: {
    platforms: {
      ios: null,
      android: null,
      macos: null,
      // Consumers import windows/ThreejsWindows.targets into their own React
      // Native Windows project and register the module and view; see
      // README.md.
      windows: null,
    },
  },
};
