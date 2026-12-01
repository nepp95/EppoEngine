# Golden-image tests

The `GoldenImage` suite renders reference scenes offscreen and compares the result with a checked-in PNG. It catches
rendering regressions that the numeric tests in the `Renderer` suite cannot see: a shader that is off by a constant, a
pass that silently stops contributing, or the two APIs drifting apart.

## Running

```sh
ctest --test-dir build/bin/Release-windows-x86_64 -R GoldenImage -V   # Vulkan and DX12 on Windows
ctest --test-dir build/bin/Release-linux-x86_64 -R GoldenImage -V     # Vulkan
```

The suite has the `graphical` label, so it needs a GPU and a display and is excluded from the CI run. On Windows CTest
registers a `GoldenImageDX12` entry next to the Vulkan one, and both compare against the same reference images, so a
passing run means the two APIs agree as well.

The suite renders in-process through `SceneRenderer` rather than shelling out to `EppoScreenshot`: a scenario drives
the frame loop that the test binary already owns, and CTest gets the second API entry for free.

## The reference scenes

Both live in the editor's `Test` project, `EppoEditor/Projects/Test/Assets`.

- `Scenes/MaterialGrid.epscene`: a 5x5 grid of spheres, metallic rising to the right and roughness rising towards the
  top, over the project's sky. It is cheap to render and exercises the shading path across the whole parameter range.
  The mesh is `Meshes/MaterialGrid.gltf`, a generated single-mesh file with one primitive and one material per sphere.
- `Scenes/Sponza.epscene`: the Sponza atrium, seen from the side aisle towards the altar. Real content, with textures,
  masked materials, curtains and many point lights.

## What is pinned

Everything that feeds the image is fixed in `EppoEngineTesting/Source/Renderer/GoldenImage.cpp`, so a difference is the
renderer's:

- 1280x720, a fixed `EditorCamera` per scene and 32 frames after the asynchronous asset loads drain.
- Manual exposure at EV100 14. Automatic exposure adapts in seconds, which would tie the image to how fast the machine
  drew the previous frames.
- TAA, the shadow filters and the occlusion noise converge over frames, not wall-clock time, so a fixed frame count is
  reproducible.

## Comparing

The reference PNGs hold 8-bit RGB, which is what the renderer's tonemap target resolves to. Three numbers are reported:

- mean absolute error, averaged over every RGB channel of every pixel (limit 1.0 of 255),
- max channel delta,
- outlier fraction: the share of pixels with a channel off by more than 8 (limit 0.2%).

The limits sit far above the noise measured on an RTX 4060: repeat runs of the same API land around 0.1-0.5 mean
absolute error, and Vulkan against a DX12-authored reference around 0.5-0.6, driven by TAA and contact-shadow noise on a
few hundred pixels.

On a failure the suite writes `<scene>.actual.png` and `<scene>.diff.png` (difference amplified eight times) next to the
reference and names them in the test output. Both are gitignored.

## Updating the references

After an intended rendering change, regenerate and *look* at the images before committing them:

```powershell
$env:EPPO_GOLDEN_UPDATE="1"
build\bin\Release-windows-x86_64\EppoEngineTesting\EppoEngineTesting.exe --gtest_filter=GoldenImage.*
```

`EPPO_GOLDEN_UPDATE=1` writes the render over the reference instead of comparing. The images live in
`EppoEngineTesting/TestData/GoldenImages` and are stored through Git LFS like every other PNG in the repository, so a
checkout needs `git lfs pull` before the suite can compare anything.
