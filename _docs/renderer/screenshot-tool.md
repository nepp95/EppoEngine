# Screenshot tool

`EppoScreenshot` renders one scene of a project offscreen and writes the final (tonemapped) image as a PNG. Use it to
check rendering changes without opening the editor, compare before/after images, or let an agent look at what it
changed. It needs a GPU (or a software Vulkan driver) and a display: it opens a small window that only hosts the
graphics device. Don't minimize that window while it runs, because a minimized window stops frame updates. On a
headless Linux machine, run it under Xvfb.

## Building

```sh
ninja EppoScreenshot_Release_x64          # Linux
msbuild EppoEngine.slnx /t:EppoScreenshot /p:Configuration=Release /p:Platform=x64   # Windows
```

The executable lands in `build/bin/<config>-<system>-x86_64/EppoScreenshot/`.

## Usage

```sh
EppoScreenshot --project EppoEditor/Projects/Test/Test.epproj \
               --scene Scenes/Sponza.epscene \
               --output shots/sponza.png \
               --width 1920 --height 1080 \
               --camera "-10,2,0.3,-5,0"
```

| Option | Meaning |
| --- | --- |
| `--project <path>` | Project file (`.epproj`). Required. |
| `--output <path>` | PNG to write (directories are created). Required. |
| `--scene <path>` | Scene asset path under the project's `Assets` folder. Defaults to the project's start scene. |
| `--width`, `--height` | Image size in pixels (default 1920x1080). |
| `--frames <n>` | Frames rendered after loading has settled, before the capture (default 16). Temporal effects such as anti-aliasing and automatic exposure need a few frames to converge. |
| `--camera x,y,z,pitch,yaw` | Free camera position in meters and orientation in degrees, instead of the scene's primary camera. Yaw -90 looks down -Z; negative pitch looks down. Without it, the scene must have a primary camera. |
| `--renderer vulkan\|dx12` | Graphics API. Defaults to Vulkan. `dx12` is available on Windows only. |
| `--engine-dir <path>` | Directory that contains `Resources/` (the engine shader sources). Defaults to the repository's `EppoEditor` folder. |
| `--help` | Print the usage text and exit. |

Exit code 0 means the PNG was written. 1 means rendering failed (the log says why), and 2 means the arguments were
invalid or the engine directory has no `Resources/Shaders`.

## How it works

The tool boots an `Application` without ImGui and pushes a `ScreenshotLayer`. The layer loads the scene and renders it
through a `SceneRenderer` at the requested size. It keeps rendering until the thread pool has no pending asset loads
(at most 2000 frames), then renders `--frames` more. It reads the final image back with `ImageCapture::Capture` and
writes it with `ImageCapture::WritePng`.

`ImageCapture` (`EppoEngine/Source/Renderer/ImageCapture.h`) works for any RGBA8 image, so tests and other tools can
read back render targets the same way.

## Tips

- Software Vulkan (Mesa lavapipe) works but is slow. Large scenes like Sponza take minutes per image there.
- To compare two builds, render the same scene and camera with each and diff the PNGs. The image is deterministic
  for a fixed frame count, except for effects that use real elapsed time, such as automatic exposure adaptation. Use
  manual exposure for exact comparisons.
