#pragma once

#include "Renderer/Features/SceneRenderContext.h"

namespace Eppo
{
    // A copy of an HDR color image with a box-filtered mip chain. Passes that need a blurred view of the scene sample
    // a mip chosen by how wide their lookup cone is: rough transmission and rough screen-space reflections.
    class ColorPyramid
    {
    public:
        ColorPyramid(std::string name, uint32_t width, uint32_t height, uint32_t maxMipLevels);

        auto Resize(uint32_t width, uint32_t height) -> void;
        // Resolves the bindless views Build uses; call before any pass of the frame binds the heap.
        auto RegisterBindlessViews() const -> void;
        // Copies `source` (same size and format) into mip 0 and filters the remaining mips. Leaves the image readable.
        auto Build(const SceneRenderContext& context, const Ref<Image>& source) -> void;

        [[nodiscard]] auto GetImage() const -> const Ref<Image>& { return m_Image; }
        [[nodiscard]] auto GetPass() const -> const Ref<RenderPass>& { return m_DownsamplePass; }

    private:
        std::string m_Name;
        uint32_t m_MaxMipLevels = 1;

        Ref<Image> m_Image = nullptr;
        Ref<RenderPass> m_DownsamplePass = nullptr;
    };
}
