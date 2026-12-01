# Adding a collider shape

A collider shape is a physics change layered on top of a full component change.
The engine funnels every collider component into a shape-agnostic `ColliderData`,
so the physics core barely changes — but the shape is still a new component and
inherits the whole [component checklist](adding-a-component.md).

## Physics core (`EppoEngine/Source/Physics`)

1. **`PhysicsWorld.h`** — add the value to `enum class ColliderShape`. If the
   shape needs a dimension the `ColliderData` struct doesn't carry yet (it has
   `HalfExtents`, `Radius`, `Height`), add the field there.

2. **`PhysicsWorld.cpp` — `AttachCollider`** — add the `case ColliderShape::Xxx`
   that builds the Box3D shape and attaches it to the body. `CreateBody`'s
   signature does not change — it just iterates `ColliderData`.

## Scene wiring (`EppoEngine/Source/Scene/Scene.cpp`)

3. **`AppendColliders`** — translate the new collider *component* into a
   `ColliderData{ .Shape = ColliderShape::Xxx, … }`. This is what feeds
   `GatherColliders`, which walks `RelationshipComponent::Children` (stopping at
   nested rigid bodies), so relationship repair at load decides which colliders a
   body ends up with.

4. **`Scene::FitColliderToMesh`** — add the overload for the new collider
   component so "fit to mesh" in the inspector works.

## The collider component itself

5. Follow **every** step in [adding-a-component.md](adding-a-component.md) for the
   new `XxxColliderComponent` — struct, both copy lists, the JSON writer and
   reader, property panel add/draw, and the scripting bridge if scripts touch it.
   The existing `BoxColliderComponent` is the reference; grep it across the tree
   to see all sites at once.

## Debug rendering

6. **`SceneRenderer::GatherWireframes`** (`Renderer/SceneRenderer.cpp`) draws
   every collider component as a wireframe while collider display is on
   (`m_ShowColliders`). Add a block for the new component; if it needs a mesh
   the renderer does not load yet, add it to `EnsureDebugMeshes`.

## Verify

Build + `ctest -R Physics` and `-R Scene`. In the editor: attach the collider,
enter play, and confirm the body simulates; save/reload and duplicate to confirm
the component round-trips.
