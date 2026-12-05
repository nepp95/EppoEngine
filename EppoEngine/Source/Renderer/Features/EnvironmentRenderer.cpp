#include "pch.h"
#include "Renderer/Features/EnvironmentRenderer.h"

#include "Project/Project.h"
#include "Renderer/DeviceManager.h"
#include "Renderer/Framebuffer.h"
#include "Renderer/Image.h"
#include "Renderer/Renderer.h"
#include "Scene/Scene.h"

#include <glm/gtc/matrix_transform.hpp>

namespace Eppo
{
    namespace
    {
        constexpr uint32_t s_EnvironmentSize = 512;
        constexpr uint32_t s_IrradianceSize = 32;
        constexpr uint32_t s_PrefilterSize = 256;
        constexpr uint32_t s_PrefilterMipLevels = 6;
        constexpr uint32_t s_DfgLutSize = 128;

        // Skybox radiance above this luminance (in skybox units) is kept out of image based lighting when the sun is
        // clamped. Typical HDR skies stay well below it; the sun disk is several orders of magnitude brighter.
        constexpr float s_SunClampLuminance = 64.0f;

        constexpr uint32_t s_SkySourceEquirectangular = 0;
        constexpr uint32_t s_SkySourceGradient = 1;
        constexpr uint32_t s_SkySourcePhysical = 2;

        // The physical sky is rebaked when the camera's altitude changes by this much (meters).
        constexpr float s_AltitudeQuantum = 50.0f;

        // Per-face inverse view-projection for the layered cube bakes (ibl_cube.hlsli).
        auto GenerateFaceInverseViewProjection(const uint32_t face) -> glm::mat4
        {
            constexpr std::array directions{
                glm::vec3(1.0f, 0.0f, 0.0f),  glm::vec3(-1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f),
                glm::vec3(0.0f, -1.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f),  glm::vec3(0.0f, 0.0f, -1.0f),
            };

            constexpr std::array ups{
                glm::vec3(0.0f, -1.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f),
                glm::vec3(0.0f, 0.0f, -1.0f), glm::vec3(0.0f, -1.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f),
            };

            const glm::mat4 projection = glm::perspective(glm::half_pi<float>(), 1.0f, 0.1f, 10.0f);
            const glm::mat4 view = glm::lookAt(glm::vec3(0.0f), directions.at(face), ups.at(face));
            return glm::inverse(projection * view);
        }

        // A pass rendering all six faces of one mip of `target` in a single instanced draw.
        auto CreateCubePass(const std::string& name, const std::string& shaderName, const Ref<Image>& target) -> Ref<RenderPass>
        {
            const auto framebuffer = CreateRef<Framebuffer>(FramebufferSpecification{
                .Width = target->GetWidth(),
                .Height = target->GetHeight(),
                .Attachments = { FramebufferTextureSpecification(target) },
                .DebugName = std::format("Framebuffer {}", name),
            });

            // FramebufferInfo carries only formats, so mip zero's handle describes every mip; passes select the mip.
            const PipelineSpecification pipelineSpec{
                .Shader = DeviceManager::Get()->GetRenderer()->GetShader(shaderName),
                .CullMode = nvrhi::RasterCullMode::None,
            };

            return CreateRef<RenderPass>(RenderPassSpecification{
                .Name = name,
                .Pipeline = CreateRef<Pipeline>(pipelineSpec, framebuffer->GetFramebuffer()->getFramebufferInfo()),
                .Framebuffer = framebuffer,
                .OwnsFramebuffer = false,
                .Subresources = nvrhi::TextureSubresourceSet(0, 1, 0, 6),
            });
        }
    }

    EnvironmentRenderer::EnvironmentRenderer(const Ref<Framebuffer>& sceneColor)
    {
        EP_PROFILE_FN("EnvironmentRenderer::EnvironmentRenderer");

        m_EnvironmentCube = Image::Create(
            ImageSpecification{
                .ImageFormat = nvrhi::Format::RGBA16_FLOAT,
                .Width = s_EnvironmentSize,
                .Height = s_EnvironmentSize,
                .MipLevels = Image::CalculateMipLevels(s_EnvironmentSize, s_EnvironmentSize),
                .IsCubemap = true,
                .IsRenderTarget = true,
                .DebugName = "Image Environment Cube",
            }
        );

        m_IrradianceCube = Image::Create(
            ImageSpecification{
                .ImageFormat = nvrhi::Format::RGBA16_FLOAT,
                .Width = s_IrradianceSize,
                .Height = s_IrradianceSize,
                .IsCubemap = true,
                .IsRenderTarget = true,
                .DebugName = "Image Irradiance Cube",
            }
        );

        m_PrefilterCube = Image::Create(
            ImageSpecification{
                .ImageFormat = nvrhi::Format::RGBA16_FLOAT,
                .Width = s_PrefilterSize,
                .Height = s_PrefilterSize,
                .MipLevels = s_PrefilterMipLevels,
                .IsCubemap = true,
                .IsRenderTarget = true,
                .DebugName = "Image Prefilter Cube",
            }
        );

        m_DfgLut = Image::Create(
            ImageSpecification{
                .ImageFormat = nvrhi::Format::RGBA16_FLOAT,
                .Width = s_DfgLutSize,
                .Height = s_DfgLutSize,
                .IsRenderTarget = true,
                .DebugName = "Image DFG LUT",
            }
        );

        m_DfgLutPass = RenderUtils::CreateFullscreenPass(
            FullscreenPassSpecification{
                .Name = "DFG LUT",
                .ShaderName = "iblDfgLut",
                .Framebuffer = CreateRef<Framebuffer>(FramebufferSpecification{
                    .Width = s_DfgLutSize,
                    .Height = s_DfgLutSize,
                    .Attachments = { FramebufferTextureSpecification(m_DfgLut) },
                    .DebugName = "Framebuffer DFG LUT",
                }),
            }
        );

        m_SkyToCubePass = CreateCubePass("Sky To Cube", "iblSkyToCube", m_EnvironmentCube);
        m_EnvironmentMipPass = CreateCubePass("Environment Mips", "iblEnvironmentMip", m_EnvironmentCube);
        m_IrradiancePass = CreateCubePass("Irradiance", "iblIrradiance", m_IrradianceCube);
        m_PrefilterPass = CreateCubePass("Prefilter", "iblPrefilter", m_PrefilterCube);

        m_SkyPass = RenderUtils::CreateFullscreenPass(
            FullscreenPassSpecification{
                .Name = "Sky",
                .ShaderName = "skybox",
                .Framebuffer = sceneColor,
            }
        );

        m_Atmosphere = CreateScopedPtr<AtmosphereRenderer>();

        m_EnvironmentUB = CreateRef<UniformBuffer>(sizeof(EnvironmentData), "UniformBuffer Environment");
        m_CubeFacesUB = CreateRef<UniformBuffer>(sizeof(glm::mat4) * 6, "UniformBuffer Cube Faces");
        m_Sampler = DeviceManager::Get()->GetRenderer()->GetSampler(
            SamplerSpecification{
                .AddressModeU = nvrhi::SamplerAddressMode::Clamp,
                .AddressModeV = nvrhi::SamplerAddressMode::Clamp,
                .AddressModeW = nvrhi::SamplerAddressMode::Clamp,
            }
        );
    }

    auto EnvironmentRenderer::Prepare(const EnvironmentSettings& settings, const LightData& lights, const glm::vec3& cameraPosition) -> void
    {
        EP_PROFILE_FN("EnvironmentRenderer::Prepare");

        m_EnvironmentData.Intensity = settings.Intensity;
        m_EnvironmentData.PrefilterMaxMip = static_cast<float>(s_PrefilterMipLevels - 1);
        m_PhysicalSky = settings.PhysicalSky;
        m_EnvironmentData.PhysicalSky = m_PhysicalSky ? 1u : 0u;

        if (m_PhysicalSky)
        {
            // The sky is lit by the scene's directional light; without one it is the night side of the planet.
            AtmosphereSun sun{};

            if (lights.HasDirectionalLight)
            {
                const glm::vec3 illuminance(lights.Directional.Illuminance);
                sun.Illuminance = glm::max(illuminance.r, glm::max(illuminance.g, illuminance.b));
                sun.Color = sun.Illuminance > 0.0f ? illuminance / sun.Illuminance : glm::vec3(0.0f);
                sun.Direction = -glm::normalize(glm::vec3(lights.Directional.Direction));
                sun.TanAngularRadius = lights.Directional.Direction.w;
            }

            m_Atmosphere->Prepare(settings.Atmosphere, sun, cameraPosition.y);

            // The cube holds luminance per lux of sunlight, so the sun's intensity can change without a rebake.
            m_EnvironmentData.Intensity = sun.Illuminance;

            const SkySource sky{
                .Physical = true,
                .Atmosphere = settings.Atmosphere,
                .SunDirection = sun.Direction,
                .SunColor = sun.Color,
                .CameraAltitude = glm::round(glm::max(cameraPosition.y, 0.0f) / s_AltitudeQuantum) * s_AltitudeQuantum,
            };

            if (m_BakedSky != sky && m_PendingSky != sky)
            {
                m_PendingSky = sky;
                m_PendingSkybox = nullptr;
            }

            return;
        }

        const SkySource sky{
            .SkyboxHandle = settings.SkyboxHandle,
            .ZenithColor = settings.ZenithColor,
            .HorizonColor = settings.HorizonColor,
            .GroundColor = settings.GroundColor,
            .ClampSun = settings.ClampSkyboxSun,
        };

        // Compare only what the active source uses: gradient colors do not matter under a skybox, and sun clamping only
        // applies to one. Otherwise dragging an unused color would rebake the whole environment every frame.
        const auto normalized = [](SkySource source) -> SkySource
        {
            if (source.SkyboxHandle)
                source.ZenithColor = source.HorizonColor = source.GroundColor = glm::vec3(0.0f);
            else
                source.ClampSun = false;

            return source;
        };

        const auto matches = [&](const std::optional<SkySource>& other) -> bool
        {
            return other && normalized(*other) == normalized(sky);
        };

        if (matches(m_BakedSky) || matches(m_PendingSky))
            return;

        Ref<Image> skybox = nullptr;

        if (sky.SkyboxHandle)
        {
            const auto& project = Project::GetActive();
            skybox = project ? project->GetAssetManager()->GetOrLoadAsset<Image>(sky.SkyboxHandle) : nullptr;
            if (!skybox)
            {
                // Bake the gradient instead and remember the request, so the failure is not retried every frame.
                Log::Error("Failed to load skybox image for handle {}; using the sky gradient.", static_cast<uint64_t>(sky.SkyboxHandle));
            }
            else if (!skybox->IsLoaded.load(std::memory_order_acquire))
            {
                // Keep the previous sky until the image has loaded; on the first frame light with the gradient meanwhile.
                if (!m_BakedSky && !m_PendingSky)
                {
                    m_PendingSky = sky;
                    m_PendingSky->SkyboxHandle = 0;
                }

                return;
            }
        }

        m_PendingSky = sky;
        m_PendingSkybox = skybox;
    }

    auto EnvironmentRenderer::RegisterBindlessViews() -> void
    {
        // Every bindless view this frame can sample, resolved before Upload writes any index: growing the descriptor
        // table relocates it, which changes every heap index.
        if (m_PendingSky)
        {
            for (uint32_t mip = 0; mip + 1 < m_EnvironmentCube->GetMipLevels(); mip++)
                static_cast<void>(m_EnvironmentCube->GetBindlessIndex(nvrhi::TextureSubresourceSet(mip, 1, 0, 6)));

            if (m_PendingSkybox)
                static_cast<void>(m_PendingSkybox->GetBindlessIndex());
        }

        static_cast<void>(m_EnvironmentCube->GetBindlessIndex());
        static_cast<void>(m_IrradianceCube->GetBindlessIndex());
        static_cast<void>(m_PrefilterCube->GetBindlessIndex());
        static_cast<void>(m_DfgLut->GetBindlessIndex());
        static_cast<void>(m_Sampler->GetBindlessIndex());

        m_Atmosphere->RegisterBindlessViews();
    }

    auto EnvironmentRenderer::Upload(const nvrhi::CommandListHandle& commandList) -> void
    {
        if (!m_CubeFacesUploaded)
        {
            std::array<glm::mat4, 6> faces{};

            for (uint32_t face = 0; face < 6; face++)
                faces.at(face) = GenerateFaceInverseViewProjection(face);

            m_CubeFacesUB->SetData(commandList, faces.data(), sizeof(faces));
            m_CubeFacesUploaded = true;
        }

        // Bound by the sky passes in every mode, so always valid.
        m_Atmosphere->Upload(commandList);

        m_EnvironmentData.EnvironmentCubeIndex = m_EnvironmentCube->GetBindlessIndex();
        m_EnvironmentData.IrradianceCubeIndex = m_IrradianceCube->GetBindlessIndex();
        m_EnvironmentData.PrefilterCubeIndex = m_PrefilterCube->GetBindlessIndex();
        m_EnvironmentData.DfgLutIndex = m_DfgLut->GetBindlessIndex();
        m_EnvironmentData.SamplerIndex = m_Sampler->GetBindlessIndex();

        m_EnvironmentUB->SetData(commandList, &m_EnvironmentData, sizeof(EnvironmentData));
    }

    auto EnvironmentRenderer::Bake(const SceneRenderContext& context) -> void
    {
        if (!m_DfgLutBaked)
        {
            BakeDfgLut(context);
            m_DfgLutBaked = true;
        }

        if (m_PhysicalSky)
            m_Atmosphere->Render(context);

        if (m_PendingSky)
        {
            BakeSky(context);
            m_BakedSky = m_PendingSky;
            m_PendingSky.reset();
            m_PendingSkybox = nullptr;
        }
    }

    auto EnvironmentRenderer::RenderSky(const SceneRenderContext& context, const Ref<Image>& depth) -> void
    {
        m_SkyPass->SetInput(0, 1, context.FrameUB);
        m_SkyPass->SetInput(0, 2, m_EnvironmentUB);
        m_SkyPass->SetInput(0, 3, m_Atmosphere->GetAtmosphereBuffer());
        m_SkyPass->SetInput(0, 0, depth);
        m_SkyPass->SetInput(0, 1, context.ExposureSB);
        m_SkyPass->Bake();

        const ScopedGpuPass scope(context.CommandBuffer, m_SkyPass->GetName());
        RenderUtils::DrawFullscreen(context.CommandBuffer, m_SkyPass);
    }

    auto EnvironmentRenderer::BakeDfgLut(const SceneRenderContext& context) const -> void
    {
        m_DfgLutPass->Bake();

        const ScopedGpuPass scope(context.CommandBuffer, m_DfgLutPass->GetName());
        RenderUtils::DrawFullscreen(context.CommandBuffer, m_DfgLutPass);
        RenderUtils::TransitionToShaderResource(context.CommandBuffer, m_DfgLut);
    }

    auto EnvironmentRenderer::BakeSky(const SceneRenderContext& context) -> void
    {
        EP_PROFILE_FN("EnvironmentRenderer::BakeSky");

        const auto& commandBuffer = context.CommandBuffer;
        const auto& commandList = commandBuffer->GetCommandList();
        const ScopedGpuPass scope(commandBuffer, "Environment Bake");

        // Sky -> environment cube, mip 0
        {
            struct PushConstants
            {
                uint32_t Source;
                uint32_t EquirectIndex;
                uint32_t SamplerIndex;
                uint32_t Padding;
                glm::vec4 ZenithColor;
                glm::vec4 HorizonColor;
                glm::vec4 GroundColor;
            } pushConstants{
                .Source =
                    m_PendingSky->Physical ? s_SkySourcePhysical : (m_PendingSkybox ? s_SkySourceEquirectangular : s_SkySourceGradient),
                .EquirectIndex = m_PendingSkybox ? m_PendingSkybox->GetBindlessIndex() : 0,
                .SamplerIndex = context.LinearWrapClampSampler->GetBindlessIndex(),
                .ZenithColor = glm::vec4(m_PendingSky->ZenithColor, 0.0f),
                .HorizonColor = glm::vec4(m_PendingSky->HorizonColor, 0.0f),
                .GroundColor = glm::vec4(m_PendingSky->GroundColor, 0.0f),
            };

            m_SkyToCubePass->SetInput(0, 1, m_CubeFacesUB);
            m_SkyToCubePass->SetInput(0, 2, m_Atmosphere->GetAtmosphereBuffer());
            m_SkyToCubePass->Bake();
            RenderUtils::DrawFullscreen(commandBuffer, m_SkyToCubePass, &pushConstants, sizeof(pushConstants), 6);
        }

        // Environment mip chain; prefiltering picks source mips by sample density, which keeps it noise free.
        m_EnvironmentMipPass->SetInput(0, 1, m_CubeFacesUB);
        m_EnvironmentMipPass->Bake();

        for (uint32_t mip = 1; mip < m_EnvironmentCube->GetMipLevels(); mip++)
        {
            const nvrhi::TextureSubresourceSet source(mip - 1, 1, 0, 6);
            commandList->setTextureState(m_EnvironmentCube->GetTexture(), source, nvrhi::ResourceStates::ShaderResource);

            struct PushConstants
            {
                uint32_t SourceIndex;
                uint32_t SamplerIndex;
            } pushConstants{
                .SourceIndex = m_EnvironmentCube->GetBindlessIndex(source),
                .SamplerIndex = context.LinearClampSampler->GetBindlessIndex(),
            };

            m_EnvironmentMipPass->SetSubresources(nvrhi::TextureSubresourceSet(mip, 1, 0, 6));
            RenderUtils::DrawFullscreen(commandBuffer, m_EnvironmentMipPass, &pushConstants, sizeof(pushConstants), 6);
        }

        RenderUtils::TransitionToShaderResource(commandBuffer, m_EnvironmentCube);

        // Convolutions share one push constant layout (iblIrradiance.hlsl / iblPrefilter.hlsl).
        struct ConvolutionPushConstants
        {
            float Roughness;
            float EnvMapSize;
            float MaxLuminance;
            float SourceMipBias;
        };

        const float maxLuminance = m_PendingSkybox && m_PendingSky->ClampSun ? s_SunClampLuminance : 65504.0f;

        m_IrradiancePass->SetInput(0, 0, m_EnvironmentCube);
        m_IrradiancePass->SetInput(0, 0, context.LinearClampSampler);
        m_IrradiancePass->SetInput(0, 1, m_CubeFacesUB);
        m_IrradiancePass->Bake();

        {
            const ConvolutionPushConstants pushConstants{
                .EnvMapSize = static_cast<float>(s_EnvironmentSize),
                .MaxLuminance = maxLuminance,
            };

            RenderUtils::DrawFullscreen(commandBuffer, m_IrradiancePass, &pushConstants, sizeof(pushConstants), 6);
        }

        m_PrefilterPass->SetInput(0, 0, m_EnvironmentCube);
        m_PrefilterPass->SetInput(0, 0, context.LinearClampSampler);
        m_PrefilterPass->SetInput(0, 1, m_CubeFacesUB);
        m_PrefilterPass->Bake();

        for (uint32_t mip = 0; mip < s_PrefilterMipLevels; mip++)
        {
            const ConvolutionPushConstants pushConstants{
                .Roughness = static_cast<float>(mip) / static_cast<float>(s_PrefilterMipLevels - 1),
                .EnvMapSize = static_cast<float>(s_EnvironmentSize),
                .MaxLuminance = maxLuminance,
                .SourceMipBias = glm::log2(static_cast<float>(s_EnvironmentSize) / static_cast<float>(s_PrefilterSize >> mip)),
            };

            m_PrefilterPass->SetSubresources(nvrhi::TextureSubresourceSet(mip, 1, 0, 6));
            RenderUtils::DrawFullscreen(commandBuffer, m_PrefilterPass, &pushConstants, sizeof(pushConstants), 6);
        }

        RenderUtils::TransitionToShaderResource(commandBuffer, m_IrradianceCube);
        RenderUtils::TransitionToShaderResource(commandBuffer, m_PrefilterCube);
    }
}
