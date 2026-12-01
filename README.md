# EppoEngine

[![CI](https://github.com/nepp95/EppoEngine/actions/workflows/ci.yml/badge.svg?branch=master)](https://github.com/nepp95/EppoEngine/actions/workflows/ci.yml)

EppoEngine is a C++20 game engine and editor I am building as a hobby, mostly to learn more about various related subjects.

It renders through nvrhi, with a Vulkan backend on Windows and Linux and a DirectX 12 backend on Windows. Vulkan is the default on every platform; DirectX 12 can be selected on Windows. The renderer is a physically based deferred pipeline with physical light units and exposure, GTAO, soft (PCSS) and contact shadows, forward transparency with thin transmission, TAA, screen-space reflections, a physical sky and volumetric fog; see [Rendering pipeline](_docs/renderer/rendering-pipeline.md). Game scripts are written in C# on .NET 10.

## Prerequisites

- Python 3.
- Vulkan SDK with `dxc` (VULKAN_SDK environment variable MUST be set!). Its DXC compiles the shaders for both Vulkan and DirectX 12.
- .NET SDK 10 (DOTNET_ROOT environment variable MUST be set!). `global.json` pins the SDK to 10.0.100 or a later 10.0 release, so a newer major SDK installed alongside is not used.
- CTest 3.21 or newer. Setup fails without it. Eppo does not use CMake to build; on Ubuntu CTest comes with the `cmake` package.
- Windows: Visual Studio 2022 or 2026 with the Desktop development with C++ workload.
- Linux: `clang`, `clang++`, Ninja 1.6 or newer, `uuid-dev` for building Premake, and the X11/OpenGL development packages required by GLFW.

```bash
sudo apt install clang cmake ninja-build uuid-dev libxinerama-dev libxcursor-dev xorg-dev libglu1-mesa-dev pkg-config
```

## Generate build files

On Windows, setup asks whether to generate Visual Studio 2022 or Visual Studio 2026 files. MSVC is the default compiler; pass `--compiler clang` to use Clang instead. Ninja is supported on Linux only.

Premake is our build system. If Premake 5.0.0-beta8 is not detected on the system, the setup will download and build it after permission is given.
Vcpkg is used for dependency management. If it is not detected on the system, the setup will download and build it after permission is given. Pass `--yes` to give permission up front.

```bat
Scripts\Setup.bat
```

Linux defaults to Ninja and Clang:

```bash
sh Scripts/setup.sh
```

Setup generates `EppoEngine.sln` for Visual Studio 2022, `EppoEngine.slnx` for Visual Studio 2026, or Linux `build.ninja` at the repository root.

To regenerate the build files later without provisioning tools or installing dependencies again, run `Scripts\GenerateBuildFiles.bat` on Windows or `sh Scripts/generatebuildfiles.sh` on Linux. It reuses the choices recorded by the last setup.

## Build

Open the generated solution in Visual Studio, or build a target with Ninja on Linux:

```bash
ninja EppoEditor_Debug_x64
ninja EppoEngineTesting_Debug_x64
```

Binaries are written to `build/bin/<Configuration>-<system>-x86_64/<Project>`. Run the editor with `EppoEditor/` as its working directory (the Visual Studio debugger does this). Without a project path argument it opens `Projects/Test/Test.epproj`.

## Tests

Premake writes a CTest manifest for each configuration. After building `EppoEngineTesting`:

```bash
ctest --test-dir build/bin/Debug-linux-x86_64 --output-on-failure
ctest --test-dir build/bin/Debug-linux-x86_64 --label-exclude graphical
```

On Windows, replace `linux` with `windows`. Suites labelled `graphical` need a display and a GPU, and CI excludes them. On Windows each graphical suite also gets a `DX12` entry that runs it on DirectX 12. The `GoldenImage` suite compares renders of reference scenes with checked-in images; see [Golden-image tests](_docs/renderer/golden-images.md).

## Documentation

[`_docs/`](_docs/README.md) holds checklists for common changes, the rendering pipeline overview, and the [`EppoScreenshot`](_docs/renderer/screenshot-tool.md) tool, which renders a scene to a PNG from the command line.

## Cleanup build files

Remove all setup and build outputs, including locally provisioned tools, with:
- Windows: `Scripts\Clean.bat`
- Linux: `sh Scripts/clean.sh`
