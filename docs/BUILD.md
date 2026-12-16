# Building from source

This guide covers building the Dead Space Mobile PC Port from source on Windows, Linux, and macOS (Apple Silicon), as well as running the lightweight asset-free test build. For contributor rules, private-data policies, test coverage, CI, and source layout, see [DEVELOPMENT.md](DEVELOPMENT.md).

## Source and submodules

`external/dynarmic` is a submodule (`https://github.com/dafioram/dynarmic`) with its own nested submodules (`fmt`, `mcl`, `robin-map`, plus `xbyak`/`zycore`/`zydis` on x86-64 and `oaknut` on ARM64). Initialize all submodules recursively before configuring:

```sh
git submodule update --init --recursive
```

No APK, game assets, or saves are needed to configure, compile, or run CTest.

## Windows (x86-64)

Use an **MSYS2 MINGW64** shell (used by CI and release builds) or **MSYS2 UCRT64** shell.

Install the toolchain and dependencies in MINGW64:

```sh
pacman -S mingw-w64-x86_64-{gcc,cmake,ninja,python,SDL2,zlib}
```

(In a UCRT64 shell, replace `mingw-w64-x86_64-` with `mingw-w64-ucrt-x86_64-`.)

Configure, build, and test:

```sh
git submodule update --init --recursive
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DBUILD_TESTING=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

The Windows build statically links SDL2 and the compiler runtimes, so `build/deadspace.exe` does not require separate MinGW or SDL2 DLLs. Windows system libraries and a desktop OpenGL driver are still required.

For building the optional Windows setup installer from an exact release tag, see [RELEASING.md](RELEASING.md).

## Linux (x86-64 and ARM64)

Install the build toolchain and development libraries (example for Debian/Ubuntu):

```sh
sudo apt install build-essential cmake ninja-build python3 libsdl2-dev zlib1g-dev libgl-dev
```

Configure, build, and test:

```sh
git submodule update --init --recursive
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DBUILD_TESTING=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

For portable Linux ARM64 (`aarch64`) builds targeting generic ARMv8-A hosts, pass `-DCMAKE_C_FLAGS="-march=armv8-a -mtune=generic" -DCMAKE_CXX_FLAGS="-march=armv8-a -mtune=generic"` during configure. Portable release archives are built in Debian 12 containers (`glibc 2.36+`); building locally links against your host distribution's libraries instead.

## macOS (Apple Silicon / ARM64)

Native Apple Silicon (`arm64`, macOS 15+) builds require Xcode Command Line Tools and Homebrew:

```sh
brew install cmake ninja sdl2
```

Configure, build, and test:

```sh
git submodule update --init --recursive
BREW_PREFIX="$(brew --prefix)"
cmake -S . -B build -G Ninja \
  -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=15.0 \
  -DCMAKE_PREFIX_PATH="$BREW_PREFIX" \
  -DDEADSPACE_BUILD_APP=ON \
  -DBUILD_TESTING=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

To bundle non-system dylibs (SDL2 / `sdl2-compat` + SDL3) into a portable `lib/` folder alongside `deadspace` with ad-hoc code signing:

```sh
python3 tools/bundle_macos_dylibs.py --binary build/deadspace --lib-dir build/macos-libs --license-dir build/macos-licenses
```

Intel Macs and Rosetta 2 are not supported, and macOS builds use OpenGL 4.1 Core Profile (Native renderer default). See [MACOS_PLAYTEST.md](MACOS_PLAYTEST.md) for macOS runtime notes.

## Asset-free test-only build

The test-only build requires only a C++20 compiler, CMake, Python 3.8+, and zlib development files—it does not need SDL2, OpenGL, Dynarmic, submodules, or an APK:

```sh
cmake -S . -B build-tests -DDEADSPACE_BUILD_APP=OFF -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build-tests --config Release
ctest --test-dir build-tests -C Release --output-on-failure
```

On Windows, run this from an MSYS2 MINGW64 or UCRT64 shell with GCC and zlib installed. The normal application build includes these tests by default; pass `-DBUILD_TESTING=OFF` to opt out. See [DEVELOPMENT.md](DEVELOPMENT.md#asset-free-tests) for what the suite covers.

## Staging portable builds

Never package a whole build directory or working tree. Use `tools/stage_build.py` to copy only allowlisted binaries, docs, notices, and checksums into a fresh staging directory, and verify it with `tools/check_assets.py --package`:

```sh
python tools/stage_build.py --platform <platform> --build-dir build --output release/staging
python tools/check_assets.py --package release/staging
```

See [RELEASING.md](RELEASING.md) for release tagging, workflow packaging, and Windows installer details.
