#ifndef SCENE_HLSLI
#define SCENE_HLSLI

// Mesh vertex layout and per-draw/per-material data shared by every pass that draws scene geometry. MaterialData
// mirrors DrawList::MaterialData in DrawList.h.

struct MeshVertex
{
    float3 Position : POSITION0;
    float3 Normal : NORMAL0;
    float2 TexCoord : TEXCOORD0;
    float4 Tangent : TANGENT0;
    uint InstanceID : SV_InstanceID;
};

struct DrawData
{
    float4x4 Transform; // submesh local transform
    uint InstanceOffset; // first entry in the instance transform buffer
    uint MaterialIndex;
    uint2 Padding;
};

// Matches MaterialTextureSlot in Material.h.
static const uint MATERIAL_TEXTURE_BASE_COLOR = 0;
static const uint MATERIAL_TEXTURE_NORMAL = 1;
static const uint MATERIAL_TEXTURE_METALLIC_ROUGHNESS = 2;
static const uint MATERIAL_TEXTURE_OCCLUSION = 3;
static const uint MATERIAL_TEXTURE_EMISSIVE = 4;
static const uint MATERIAL_TEXTURE_CLEARCOAT = 5;
static const uint MATERIAL_TEXTURE_CLEARCOAT_ROUGHNESS = 6;
static const uint MATERIAL_TEXTURE_SPECULAR = 7;
static const uint MATERIAL_TEXTURE_SPECULAR_COLOR = 8;
static const uint MATERIAL_TEXTURE_TRANSMISSION = 9;
static const uint MATERIAL_TEXTURE_SHEEN_COLOR = 10;
static const uint MATERIAL_TEXTURE_SHEEN_ROUGHNESS = 11;
static const uint MATERIAL_TEXTURE_COUNT = 12;

static const uint MATERIAL_ALPHA_MODE_MASK = 0x3u;
static const uint MATERIAL_ALPHA_MODE_OPAQUE = 0u;
static const uint MATERIAL_ALPHA_MODE_CUTOFF = 1u;
static const uint MATERIAL_ALPHA_MODE_BLEND = 2u;
static const uint MATERIAL_FLAG_DOUBLE_SIDED = 1u << 2u;

struct MaterialTextureRef
{
    int ImageIndex; // bindless resource index, -1 when the slot has no texture
    uint SamplerIndex; // bindless sampler index
};

struct MaterialData
{
    MaterialTextureRef Textures[MATERIAL_TEXTURE_COUNT];
    float4 BaseColor;
    float3 Emissive; // emissive factor * KHR_materials_emissive_strength
    float Metallic;
    float Roughness;
    float NormalScale;
    float OcclusionStrength;
    float AlphaCutoff;
    float3 SpecularColor; // KHR_materials_specular
    float Specular;
    float Ior; // KHR_materials_ior
    float Clearcoat; // KHR_materials_clearcoat
    float ClearcoatRoughness;
    uint Flags; // bits 0-1 alpha mode, bit 2 double sided
    float3 SheenColor; // KHR_materials_sheen
    float SheenRoughness;
    float Transmission; // KHR_materials_transmission
    // Scalars, not a float3: std430 would align a float3 to 16 bytes and grow the stride past the C++ struct.
    float Padding0;
    float Padding1;
    float Padding2;
};

bool HasMaterialTexture(const MaterialData material, const uint slot)
{
    return material.Textures[slot].ImageIndex >= 0;
}

float4 SampleMaterialTexture(const MaterialData material, const uint slot, const float2 uv)
{
    Texture2D texture = ResourceDescriptorHeap[NonUniformResourceIndex(material.Textures[slot].ImageIndex)];
    SamplerState textureSampler = SamplerDescriptorHeap[NonUniformResourceIndex(material.Textures[slot].SamplerIndex)];
    return texture.Sample(textureSampler, uv);
}

float SampleMaterialAlpha(const MaterialData material, const float2 uv)
{
    float alpha = material.BaseColor.a;

    if (HasMaterialTexture(material, MATERIAL_TEXTURE_BASE_COLOR))
        alpha *= SampleMaterialTexture(material, MATERIAL_TEXTURE_BASE_COLOR, uv).a;

    return alpha;
}

#endif
