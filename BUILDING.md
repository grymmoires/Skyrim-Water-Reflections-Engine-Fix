# Building WaterReflectionsEngineFix

Requirements:

- Visual Studio 2022 Build Tools with the C++ toolchain
- CMake 3.28 or newer
- vcpkg
- CommonLibSSE-NG from the alandtse/CommonLibVR `ng` lineage

Configure from a Visual Studio x64 developer shell:

```text
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 ^
  -DCMAKE_TOOLCHAIN_FILE=<vcpkg>/scripts/buildsystems/vcpkg.cmake ^
  -DVCPKG_TARGET_TRIPLET=x64-windows-static ^
  -DCOMMONLIBSSE_NG_DIR=<CommonLibSSE-NG>
```

Build the Release configuration:

```text
cmake --build build --config Release --parallel
```

The post-build step assembles the mod-manager layout under `dist/`. Third-party source dependencies are not bundled in this review snapshot; vcpkg resolves the manifest dependencies, and `COMMONLIBSSE_NG_DIR` points CMake at the CommonLibSSE-NG checkout.

Read `TECHNICAL_NOTES.md` before changing the raw addresses, object offsets, pointer validation, refcount operations, or hook lifecycle.
