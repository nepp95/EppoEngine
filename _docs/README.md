# docs

Short "what to touch" checklists for changes where one new *type* ripples across
many files. These are maps, not tutorials — they list the touchpoints so nothing
is silently dropped. None of these lists is compiler-enforced: a missing entry
usually means the type quietly vanishes from copy, save, packing, or the
inspector rather than failing to build.

File paths are stable; line numbers are not — grep for the anchor symbols named
in each doc. The "Verify" steps shorten test runs to `ctest -R <Suite>`; run that
from `build/bin/<Configuration>-<system>-x86_64` or add
`--test-dir build/bin/<Configuration>-<system>-x86_64`, as in the
[README](../README.md#tests).

- [Adding an asset type](adding-an-asset-type.md)
- [Adding a component](adding-a-component.md)
- [Adding a script internal call](adding-a-script-internal-call.md)
- [Adding an event type](adding-an-event-type.md)
- [Adding a collider shape](adding-a-collider-shape.md)
- [Rendering pipeline](renderer/rendering-pipeline.md)

Tools:

- [Screenshot tool](renderer/screenshot-tool.md): render a scene to a PNG from the command line
- [Golden-image tests](renderer/golden-images.md): render the reference scenes and compare them to the checked-in images

## Note on scene serialization

There is **one** scene format: the `.epscene` JSON. `SceneSerializer` writes it
with `Serialize(path)` and reads it with `Deserialize(path)`; the third overload,
`Deserialize(const Buffer&)`, parses the same JSON bytes and both readers funnel
into `DeserializeScene`. The exporter does not re-encode scenes — `ProjectExporter`
copies each `.epscene` file's bytes into `Game.eppak` as the packed payload, so
the runtime loads exactly what the editor saved.

So new per-entity or per-scene data needs the JSON writer (`SerializeEntity`),
the JSON reader (`DeserializeScene`), and the copy paths in `Scene.cpp` — not a
second binary format. See [adding a component](adding-a-component.md).
