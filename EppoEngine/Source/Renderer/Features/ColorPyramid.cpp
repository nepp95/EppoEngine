#include "pch.h"
#include "Renderer/Features/ColorPyramid.h"

#include "Renderer/Framebuffer.h"
#include "Renderer/Image.h"

namespace Eppo
{
    ColorPyramid::ColorPyramid(std::string name, const uint32_t width, const uint32_t height, const uint32_t maxMipLevels)
        : m_Name(std::move(name)), m_MaxMipLevels(maxMipLevels)
    {
        Resize(width, height);
    }

    auto ColorPyramid::Resize(const uint32_t width, const uint32_t height) -> void
    {
        m_Image = Image::Create(
            ImageSpecification{
                .ImageFormat = nvrhi::Format::RGBA16_FLOAT,
                .Width = width,
                .Height = height,
                .MipLevels = glm::min(m_MaxMipLevels, Image::CalculateMipLevels(width, height)),
                .IsRenderTarget = true,
                .DebugName = "Image " + m_Name,
            }
        );

        m_DownsamplePass = RenderUtils::CreateFullscreenPass(
            FullscreenPassSpecification{
                .Name = m_Name,
                .ShaderName = "downsample",
                .Framebuffer = CreateRef<Framebuffer>(FramebufferSpecification{
                    .Width = width,
                    .Height = height,
                    .Attachments = { FramebufferTextureSpecification(m_Image) },
                    .DebugName = "Framebuffer " + m_Name,
                }),
            }
        );
    }

    auto ColorPyramid::RegisterBindlessViews() const -> void
    {
        for (uint32_t mip = 0; mip < m_Image->GetMipLevels(); mip++)
            static_cast<void>(m_Image->GetBindlessIndex(nvrhi::TextureSubresourceSet(mip, 1, 0, 1)));

        static_cast<void>(m_Image->GetBindlessIndex());
    }

    auto ColorPyramid::Build(const SceneRenderContext& context, const Ref<Image>& source) -> void
    {
        struct PushConstants
        {
            uint32_t SourceIndex;
            uint32_t SamplerIndex;
        };

        const auto& commandList = context.CommandBuffer->GetCommandList();
        commandList->copyTexture(m_Image->GetTexture(), nvrhi::TextureSlice(), source->GetTexture(), nvrhi::TextureSlice());

        // Every further mip halves the previous one; the source mip is read bindlessly, so its state is set by hand.
        m_DownsamplePass->Bake();

        for (uint32_t mip = 1; mip < m_Image->GetMipLevels(); mip++)
        {
            const nvrhi::TextureSubresourceSet sourceSubresource(mip - 1, 1, 0, 1);
            commandList->setTextureState(m_Image->GetTexture(), sourceSubresource, nvrhi::ResourceStates::ShaderResource);

            m_DownsamplePass->SetSubresources(nvrhi::TextureSubresourceSet(mip, 1, 0, 1));

            const PushConstants pushConstants{
                .SourceIndex = m_Image->GetBindlessIndex(sourceSubresource),
                .SamplerIndex = context.LinearClampSampler->GetBindlessIndex(),
            };

            RenderUtils::DrawFullscreen(context.CommandBuffer, m_DownsamplePass, pushConstants);
        }

        RenderUtils::TransitionToShaderResource(context.CommandBuffer, m_Image);
    }
}
