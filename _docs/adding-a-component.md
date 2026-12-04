# Adding a component

A component is a plain `struct` in the ECS registry. The struct is one line of
work; the cost is that every system that walks components must learn about it.
Nothing here is compiler-enforced — a missing entry silently drops the component
from copy, save, packing, or the inspector. Grep the named symbols.

## Engine (`EppoEngine/Source/Scene`)

1. **`Components.h`** — define the `struct`. Keep a default constructor and a copy
   constructor (EnTT copies components); match the surrounding style.

2. **`Scene.cpp` — copy paths (two lists, keep in sync):**
   - `TryCopyComponent<T>` in `Scene::DuplicateEntity` (entity duplication).
   - `CopyComponent<T>` in `Scene::Copy` (whole-scene copy, e.g. the play-mode
     snapshot).
   Miss one and the component vanishes on duplicate or on entering play.

3. **`SceneSerializer.cpp` — JSON path:** add a write block in `SerializeEntity`
   and a matching read block in `DeserializeScene` (`SceneSerializer::Deserialize`,
   both the path and the `Buffer` overload, call into it). JSON key = struct name;
   read fields with `c.value("Field", nc.Field)` so older scenes keep defaults.

4. **Runtime systems (only if the component drives behavior)** — wire it into the
   relevant `m_Registry.view<T>()` loop in `OnRuntimeStart`/`OnUpdateRuntime`
   (physics, cameras, scripts, render submission). Pure data components skip this.

## Editor (`EppoEditor/Source/Panels/PropertyPanel.cpp`)

5. **`DrawAddComponentEntry<T>("Label")`** — add to the `AddComponent` popup.
6. **`DrawComponent<T>(entity, [](auto& c){ … })`** — add the inspector UI block.

## Scripting (only if scripts read/write the component)

Skip entirely for editor-only data. Otherwise each of these is required — a
missing table entry only fails when a script makes the call. See
[adding-a-script-internal-call.md](adding-a-script-internal-call.md) for the
mechanics; per component you add:

7. **`ScriptGlue.cpp`** — cases in `Entity_HasComponent`, `Entity_AddComponent`,
   `Entity_RemoveComponent`; the `TComponent_GetX`/`SetX` accessors; and an entry
   per accessor in the registration table (`ScriptGlue::GetInternalCalls`) at
   the bottom of the file.
8. **`InternalCalls.cs`** — the `delegate* unmanaged[Cdecl]` shim per accessor.
9. **`Components.cs`** — the managed `class TComponent : Component`.

## Verify

Build + `ctest -R Scene` (add `-R Scripting`/`-R ScriptMarshalling` if you touched
the bridge). In the editor: add the component, **save and reload**, and
**duplicate** the entity — confirm values survive both. Export the project and
confirm the runtime scene still has it: the pack carries the same `.epscene` JSON,
so this only re-tests the writer/reader pair you just edited.
