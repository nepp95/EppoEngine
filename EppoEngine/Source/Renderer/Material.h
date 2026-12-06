#pragma once

#include "Renderer/DescriptorManager.h"
#include "Renderer/Sampler.h"

namespace Eppo
{
    enum class MaterialAlphaMode : uint32_t
    {
        Opaque = 0, // Alpha ignored
        Mask = 1, // Alpha tested against AlphaCutoff
        Blend = 2, // Alpha blended (not drawn by the deferred passes)
    };

    // Texture inputs of the glTF 2.0 metallic-roughness model and the KHR material extensions Eppo supports.
    enum class MaterialTextureSlot : uint32_t
    {
        BaseColor = 0, // sRGB rgb = base color, a = alpha
        Normal, // tangent-space normal
        MetallicRoughness, // g = roughness, b = metallic
        Occlusion, // r = ambient occlusion
        Emissive, // sRGB rgb = emissive color
        Clearcoat, // KHR_materials_clearcoat: r = clearcoat
        ClearcoatRoughness, // KHR_materials_clearcoat: g = clearcoat roughness
        Specular, // KHR_materials_specular: a = specular
        SpecularColor, // KHR_materials_specular: sRGB rgb = specular color
        Transmission, // KHR_materials_transmission: r = transmission
        SheenColor, // KHR_materials_sheen: sRGB rgb = sheen color
        SheenRoughness, // KHR_materials_sheen: a = sheen roughness

        Count
    };

    struct MaterialTexture
    {
        Ref<BindlessHandle> Image = nullptr;
        Ref<Sampler> Sampler = nullptr;

        [[nodiscard]] auto IsValid() const -> bool { return Image != nullptr; }

        // Slots, not shader indices: DrawList resolves them against the descriptor table when it uploads, because the
        // table can move in the heap between preparing a frame and uploading it.
        // NOTE: This converts a uint32 to a int32 which loses half the range.
        //       Currently this is no issue since our handles won't ever reach that far,
        //       But this might change in the future.
        [[nodiscard]] auto GetImageSlot() const -> int32_t { return Image ? static_cast<int32_t>(Image->Index) : -1; }
        [[nodiscard]] auto GetSamplerSlot() const -> uint32_t { return Sampler ? Sampler->GetBindlessHandle().Index : 0; }
    };

    struct Material
    {
        std::array<MaterialTexture, static_cast<size_t>(MaterialTextureSlot::Count)> Textures;

        // Core metallic-roughness
        glm::vec4 BaseColor = glm::vec4(0.5f, 0.5f, 0.5f, 1.0f);
        float Roughness = 1.0f;
        float Metallic = 0.0f;
        float NormalScale = 1.0f;
        float OcclusionStrength = 1.0f;
        glm::vec3 EmissiveFactor = glm::vec3(0.0f);
        float EmissiveStrength = 1.0f; // KHR_materials_emissive_strength

        // KHR_materials_ior and KHR_materials_specular
        float Ior = 1.5f;
        float SpecularFactor = 1.0f;
        glm::vec3 SpecularColorFactor = glm::vec3(1.0f);

        // KHR_materials_clearcoat
        float ClearcoatFactor = 0.0f;
        float ClearcoatRoughnessFactor = 0.0f;

        // KHR_materials_transmission (thin-walled: KHR_materials_volume is not supported)
        float TransmissionFactor = 0.0f;

        // KHR_materials_sheen
        glm::vec3 SheenColorFactor = glm::vec3(0.0f);
        float SheenRoughnessFactor = 0.0f;

        MaterialAlphaMode AlphaMode = MaterialAlphaMode::Opaque;
        float AlphaCutoff = 0.5f;
        bool DoubleSided = false;

        // Transparent surfaces are drawn by the forward pass instead of the G-buffer and cast no shadows.
        [[nodiscard]] auto IsTransparent() const -> bool { return AlphaMode == MaterialAlphaMode::Blend || TransmissionFactor > 0.0f; }

        [[nodiscard]] auto GetTexture(const MaterialTextureSlot slot) const -> const MaterialTexture&
        {
            return Textures.at(static_cast<size_t>(slot));
        }

        [[nodiscard]] auto GetTexture(const MaterialTextureSlot slot) -> MaterialTexture& { return Textures.at(static_cast<size_t>(slot)); }
    };
}
