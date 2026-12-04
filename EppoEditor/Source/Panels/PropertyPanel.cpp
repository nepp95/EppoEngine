#include "Panels/PropertyPanel.h"

#include "Panels/PropertyWidgets.h"

#include <glm/gtc/type_ptr.hpp>
#include <imgui_stdlib.h>

namespace Eppo
{
    namespace Utils
    {
        // Renders an editor widget for a single script field, mutating the value
        // buffer in place. ImGui reads/writes the typed value directly. Returns
        // true on the frames the user changes the value, so the caller can push
        // the edit to a live script instance during play.
        static auto DrawScriptField(const ScriptField& field, ScriptFieldValue& value) -> bool
        {
            const std::string label = "##" + field.Name;
            void* data = value.Buffer.data();

            PropertyWidgets::Label(field.Name.c_str());

            switch (field.Type)
            {
                case ScriptFieldType::Float:
                    return ImGui::DragScalar(label.c_str(), ImGuiDataType_Float, data, 0.1f);
                case ScriptFieldType::Double:
                    return ImGui::InputScalar(label.c_str(), ImGuiDataType_Double, data);
                case ScriptFieldType::Bool:
                    return ImGui::Checkbox(label.c_str(), reinterpret_cast<bool*>(data));
                case ScriptFieldType::Char:
                    return ImGui::InputScalar(label.c_str(), ImGuiDataType_U16, data);
                case ScriptFieldType::Int16:
                    return ImGui::InputScalar(label.c_str(), ImGuiDataType_S16, data);
                case ScriptFieldType::Int32:
                    return ImGui::DragScalar(label.c_str(), ImGuiDataType_S32, data);
                case ScriptFieldType::Int64:
                    return ImGui::InputScalar(label.c_str(), ImGuiDataType_S64, data);
                case ScriptFieldType::Byte:
                    return ImGui::InputScalar(label.c_str(), ImGuiDataType_U8, data);
                case ScriptFieldType::UInt16:
                    return ImGui::InputScalar(label.c_str(), ImGuiDataType_U16, data);
                case ScriptFieldType::UInt32:
                    return ImGui::InputScalar(label.c_str(), ImGuiDataType_U32, data);
                case ScriptFieldType::UInt64:
                    return ImGui::InputScalar(label.c_str(), ImGuiDataType_U64, data);
                case ScriptFieldType::Vector2:
                    return ImGui::DragScalarN(label.c_str(), ImGuiDataType_Float, data, 2, 0.1f);
                case ScriptFieldType::Vector3:
                    return ImGui::DragScalarN(label.c_str(), ImGuiDataType_Float, data, 3, 0.1f);
                case ScriptFieldType::Vector4:
                    return ImGui::DragScalarN(label.c_str(), ImGuiDataType_Float, data, 4, 0.1f);
                case ScriptFieldType::Entity:
                    return ImGui::InputScalar(label.c_str(), ImGuiDataType_U64, data);
                default:
                    ImGui::TextDisabled("(unsupported type)");
                    return false;
            }
        }

        // The lock toggles of a rigid body: one row with an X, Y and Z checkbox.
        static auto DrawAxisLocks(const char* label, bool& x, bool& y, bool& z) -> void
        {
            PropertyWidgets::Label(label);
            ImGui::PushID(label);
            ImGui::Checkbox("X", &x);
            ImGui::SameLine();
            ImGui::Checkbox("Y", &y);
            ImGui::SameLine();
            ImGui::Checkbox("Z", &z);
            ImGui::PopID();
        }

        // The shape-specific rows are drawn by the caller; these are shared by every collider.
        template<typename T>
        static auto DrawColliderMaterial(T& component) -> void
        {
            PropertyWidgets::Label("Offset");
            ImGui::DragFloat3("##Offset", &component.Offset.x, 0.05f);
            PropertyWidgets::Label("Density");
            ImGui::DragFloat("##Density", &component.Density, 0.05f, 0.0f, 0.0f);
            PropertyWidgets::Label("Friction");
            ImGui::DragFloat("##Friction", &component.Friction, 0.01f, 0.0f, 1.0f);
            PropertyWidgets::Label("Restitution");
            ImGui::DragFloat("##Restitution", &component.Restitution, 0.01f, 0.0f, 1.0f);
        }
    }

    auto PropertyPanel::RenderGui() -> void
    {
        ScopedBegin scopedBegin("Properties");

        Entity entity = GetSelectedEntity();
        if (!entity)
            return;

        // Name field and the add button share one row, with the button flush right.
        const ImGuiStyle& style = ImGui::GetStyle();
        const float addButtonWidth = ImGui::CalcTextSize("Add Component").x + style.FramePadding.x * 2.0f;

        if (entity.HasComponent<TagComponent>())
        {
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - addButtonWidth - style.ItemSpacing.x);
            ImGui::InputText("##Tag", &entity.GetComponent<TagComponent>().Tag);
            ImGui::SameLine();
        }

        if (ImGui::Button("Add Component", ImVec2(addButtonWidth, 0.0f)))
            ImGui::OpenPopup("AddComponent");

        if (ImGui::BeginPopup("AddComponent"))
        {
            DrawAddComponentEntry<MeshComponent>("Mesh");
            DrawAddComponentEntry<CameraComponent>("Camera");
            DrawAddComponentEntry<DirectionalLightComponent>("Directional Light");
            DrawAddComponentEntry<PointLightComponent>("Point Light");
            DrawAddComponentEntry<ScriptComponent>("Script");
            DrawAddComponentEntry<RigidBodyComponent>("Rigid Body");
            DrawAddComponentEntry<BoxColliderComponent>("Box Collider");
            DrawAddComponentEntry<SphereColliderComponent>("Sphere Collider");
            DrawAddComponentEntry<CapsuleColliderComponent>("Capsule Collider");
            DrawAddComponentEntry<CylinderColliderComponent>("Cylinder Collider");

            ImGui::EndPopup();
        }

        ImGui::Spacing();

        DrawComponent<TransformComponent>(
            "Transform", entity,
            [](auto& component) -> auto
            {
                // A label column sized to the longest label leaves the three fields as much room as possible.
                const float labelWidth = ImGui::CalcTextSize("Translation").x + ImGui::GetStyle().ItemSpacing.x;

                if (!PropertyWidgets::BeginTable("##Transform", labelWidth))
                    return;

                PropertyWidgets::Vec3("Translation", component.Translation, 0.0f);
                PropertyWidgets::Vec3("Rotation", component.Rotation, 0.0f);
                PropertyWidgets::Vec3("Scale", component.Scale, 1.0f);
                PropertyWidgets::EndTable();
            },
            false
        );

        DrawComponent<MeshComponent>(
            "Mesh", entity,
            [](auto& component) -> auto
            {
                const auto& assetManager = Project::GetActive()->GetAssetManager();
                const bool assigned = component.MeshHandle != 0;
                const std::string text =
                    assigned ? assetManager->GetOrLoadAsset<Mesh>(component.MeshHandle)->GetName() : "None (drop a mesh)";

                PropertyWidgets::Label("Mesh");

                const bool trailingClicked = PropertyWidgets::AssetSlot(
                    "MeshSlot", text, assigned, AssetType::Mesh, assigned ? "X" : "+",
                    [&component](const AssetHandle handle)
                    {
                        component.MeshHandle = handle;
                    }
                );

                if (!assigned)
                    ImGui::SetItemTooltip("Create a primitive mesh");

                if (trailingClicked)
                {
                    if (assigned)
                        component.MeshHandle = 0;
                    else
                        ImGui::OpenPopup("CreateMesh");
                }

                if (ImGui::BeginPopup("CreateMesh"))
                {
                    if (ImGui::MenuItem("Cone"))
                        component.MeshHandle = static_cast<uint64_t>(MeshPrimitiveType::Cone);

                    if (ImGui::MenuItem("Cube"))
                        component.MeshHandle = static_cast<uint64_t>(MeshPrimitiveType::Cube);

                    if (ImGui::MenuItem("Cylinder"))
                        component.MeshHandle = static_cast<uint64_t>(MeshPrimitiveType::Cylinder);

                    if (ImGui::MenuItem("Sphere"))
                        component.MeshHandle = static_cast<uint64_t>(MeshPrimitiveType::Sphere);

                    ImGui::EndPopup();
                }
            }
        );

        DrawComponent<CameraComponent>(
            "Camera", entity,
            [](auto& component) -> auto
            {
                PropertyWidgets::Label("Primary");
                ImGui::Checkbox("##Primary", &component.Primary);

                float verticalFov = component.Camera.GetPerspectiveVerticalFov();
                PropertyWidgets::Label("Vertical FOV");

                if (ImGui::DragFloat("##VerticalFov", &verticalFov, 0.1f, 1.0f, 179.0f))
                    component.Camera.SetPerspectiveVerticalFov(verticalFov);

                float nearClip = component.Camera.GetPerspectiveNearClip();
                PropertyWidgets::Label("Near Clip");

                if (ImGui::DragFloat("##NearClip", &nearClip, 0.01f, 0.001f, 0.0f))
                    component.Camera.SetPerspectiveNearClip(nearClip);

                float farClip = component.Camera.GetPerspectiveFarClip();
                PropertyWidgets::Label("Far Clip");

                if (ImGui::DragFloat("##FarClip", &farClip, 1.0f, 0.0f, 0.0f))
                    component.Camera.SetPerspectiveFarClip(farClip);
            }
        );

        DrawComponent<DirectionalLightComponent>(
            "Directional Light", entity,
            [](auto& component) -> auto
            {
                PropertyWidgets::Label("Color");
                ImGui::ColorEdit3("##Color", glm::value_ptr(component.Color));

                PropertyWidgets::Label("Illuminance (lux)");
                ImGui::DragFloat("##Illuminance", &component.Intensity, 100.0f, 0.0f, 200000.0f, "%.0f", ImGuiSliderFlags_Logarithmic);
                ImGui::SetItemTooltip("Direct sunlight ~100,000 lx, overcast daylight ~10,000 lx, moonlight ~0.3 lx.");

                if (component.Intensity < 0.0f)
                    component.Intensity = 0.0f;

                PropertyWidgets::Label("Angular diameter");
                ImGui::DragFloat("##AngularDiameter", &component.AngularDiameter, 0.01f, 0.0f, 10.0f, "%.2f deg");
                ImGui::SetItemTooltip("Apparent size of the light source; the sun is ~0.53 deg. Larger values soften shadows faster.");
            }
        );

        DrawComponent<PointLightComponent>(
            "Point Light", entity,
            [](auto& component) -> auto
            {
                PropertyWidgets::Label("Color");
                ImGui::ColorEdit3("##Color", glm::value_ptr(component.Color));

                PropertyWidgets::Label("Power (lm)");
                ImGui::DragFloat("##Power", &component.Intensity, 10.0f, 0.0f, 1000000.0f, "%.0f", ImGuiSliderFlags_Logarithmic);
                ImGui::SetItemTooltip("Luminous power. A 60 W incandescent bulb emits ~800 lm, a candle ~12 lm.");

                if (component.Intensity < 0.0f)
                    component.Intensity = 0.0f;

                PropertyWidgets::Label("Range");
                ImGui::DragFloat("##Range", &component.Range, 0.1f, 0.01f, 0.0f);

                if (component.Range < 0.01f)
                    component.Range = 0.01f;
            }
        );

        DrawComponent<ScriptComponent>(
            "Script", entity,
            [entity](auto& component)
            {
                if (!ScriptEngine::IsInitialized())
                {
                    ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "Script runtime not initialized");
                    return;
                }

                auto& scriptEngine = ScriptEngine::Get();
                const auto& classes = scriptEngine.GetClasses();
                const bool valid = scriptEngine.IsValidScriptClass(component.ClassName);

                if (!PropertyWidgets::BeginTable("##ScriptFields"))
                    return;

                const char* preview = component.ClassName.empty() ? "(none)" : component.ClassName.c_str();
                PropertyWidgets::Label("Class");

                if (ImGui::BeginCombo("##Class", preview))
                {
                    for (const auto& cls : classes)
                    {
                        const bool selected = cls.GetFullName() == component.ClassName;
                        if (ImGui::Selectable(cls.GetFullName().c_str(), selected))
                            component.ClassName = cls.GetFullName();

                        if (selected)
                            ImGui::SetItemDefaultFocus();
                    }

                    ImGui::EndCombo();
                }

                static const std::vector<ScriptField> noFields;
                const int32_t classIndex = valid ? scriptEngine.FindClassIndex(component.ClassName) : -1;
                const bool hasFields = classIndex >= 0 && !classes[classIndex].GetFields().empty();

                // The side table owns the editor-time field values (keyed by UUID).
                const auto uuid = entity.GetUUID();

                // While a script is running, its engine-owned instance is the source
                // of truth, so we show and edit that value directly. Editing it does
                // not touch the serialized side table, so stopping play restores the
                // editor-time values. A null handle means edit mode (or a script that
                // failed to instantiate) — fall back to a stored override or the
                // declared initializer.
                ScriptInstance* instance = hasFields ? scriptEngine.GetEntityInstance(uuid) : nullptr;
                const auto& fields = hasFields ? classes[classIndex].GetFields() : noFields;

                for (int32_t i = 0; i < static_cast<int32_t>(fields.size()); i++)
                {
                    const auto& field = fields[i];
                    if (field.Type == ScriptFieldType::None)
                        continue;

                    ImGui::PushID(field.Name.c_str());

                    if (instance)
                    {
                        // Seed the widget from the running instance's current value
                        // (the script may have changed it), then push edits back.
                        ScriptFieldValue liveValue{ .Type = field.Type };
                        instance->GetFieldValue(i, liveValue.Buffer.data());

                        if (Utils::DrawScriptField(field, liveValue))
                            instance->SetFieldValue(i, liveValue.Buffer.data());
                    }
                    else
                    {
                        ScriptFieldValue displayedValue = scriptEngine.GetFieldValueOrDefault(uuid, classIndex, i);

                        if (Utils::DrawScriptField(field, displayedValue))
                            scriptEngine.GetFieldMap(uuid)[field.Name] = displayedValue;
                    }

                    ImGui::PopID();
                }

                PropertyWidgets::EndTable();

                if (!component.ClassName.empty() && !valid)
                    ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "Unknown script class");
            },
            false
        );

        DrawComponent<RigidBodyComponent>(
            "Rigid Body", entity,
            [](auto& component)
            {
                const char* types[] = { "Static", "Kinematic", "Dynamic" };
                int current = static_cast<int>(component.Type);
                PropertyWidgets::Label("Body Type");

                if (ImGui::Combo("##BodyType", &current, types, IM_ARRAYSIZE(types)))
                    component.Type = static_cast<RigidBodyComponent::BodyType>(current);

                PropertyWidgets::Label("Gravity Scale");
                ImGui::DragFloat("##GravityScale", &component.GravityScale, 0.05f, 0.0f, 0.0f);
                PropertyWidgets::Label("Linear Damping");
                ImGui::DragFloat("##LinearDamping", &component.LinearDamping, 0.01f, 0.0f, 0.0f);
                PropertyWidgets::Label("Angular Damping");
                ImGui::DragFloat("##AngularDamping", &component.AngularDamping, 0.01f, 0.0f, 0.0f);

                Utils::DrawAxisLocks("Lock Position", component.LockLinearX, component.LockLinearY, component.LockLinearZ);
                Utils::DrawAxisLocks("Lock Rotation", component.LockAngularX, component.LockAngularY, component.LockAngularZ);
            }
        );

        DrawComponent<BoxColliderComponent>(
            "Box Collider", entity,
            [](auto& component)
            {
                PropertyWidgets::Label("Half Size");
                ImGui::DragFloat3("##HalfSize", &component.HalfSize.x, 0.05f, 0.0f, 0.0f);
                Utils::DrawColliderMaterial(component);
            }
        );

        DrawComponent<SphereColliderComponent>(
            "Sphere Collider", entity,
            [](auto& component)
            {
                PropertyWidgets::Label("Radius");
                ImGui::DragFloat("##Radius", &component.Radius, 0.05f, 0.0f, 0.0f);
                Utils::DrawColliderMaterial(component);
            }
        );

        DrawComponent<CapsuleColliderComponent>(
            "Capsule Collider", entity,
            [](auto& component)
            {
                PropertyWidgets::Label("Radius");
                ImGui::DragFloat("##Radius", &component.Radius, 0.05f, 0.0f, 0.0f);
                PropertyWidgets::Label("Height");
                ImGui::DragFloat("##Height", &component.Height, 0.05f, 0.0f, 0.0f);
                Utils::DrawColliderMaterial(component);
            }
        );

        DrawComponent<CylinderColliderComponent>(
            "Cylinder Collider", entity,
            [](auto& component)
            {
                PropertyWidgets::Label("Radius");
                ImGui::DragFloat("##Radius", &component.Radius, 0.05f, 0.0f, 0.0f);
                PropertyWidgets::Label("Height");
                ImGui::DragFloat("##Height", &component.Height, 0.05f, 0.0f, 0.0f);
                Utils::DrawColliderMaterial(component);
            }
        );
    }

    template<typename T>
    auto PropertyPanel::DrawAddComponentEntry(const std::string& label) const -> void
    {
        if (!GetSelectedEntity().HasComponent<T>())
        {
            if (ImGui::MenuItem(label.c_str()))
            {
                T& component = GetSelectedEntity().AddComponent<T>();
                if constexpr (
                    std::same_as<T, BoxColliderComponent> || std::same_as<T, SphereColliderComponent> ||
                    std::same_as<T, CapsuleColliderComponent> || std::same_as<T, CylinderColliderComponent>
                )
                    GetSceneContext()->FitColliderToMesh(GetSelectedEntity(), component);
                ImGui::CloseCurrentPopup();
            }
        }
    }

    template<typename T, typename FN>
    auto PropertyPanel::DrawComponent(const char* label, Entity entity, FN uiFn, const bool propertyTable) -> void
    {
        if (!entity.HasComponent<T>())
            return;

        auto& c = entity.GetComponent<T>();

        ImGui::PushID(label);

        bool keepComponent = true;
        const bool opened = ImGui::CollapsingHeader(label, &keepComponent, ImGuiTreeNodeFlags_DefaultOpen);

        // Components that lay out their own rows (the script fields table) opt out of the shared property table.
        if (opened && (!propertyTable || PropertyWidgets::BeginTable("##Properties")))
        {
            uiFn(c);

            if (propertyTable)
                PropertyWidgets::EndTable();

            ImGui::Spacing();
        }

        ImGui::PopID();

        if (!keepComponent)
            entity.RemoveComponent<T>();
    }
}
