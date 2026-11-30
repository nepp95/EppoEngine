#pragma once

#include "Core/Base.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <vector>

namespace Eppo
{
    class Image;

    // An 8-bit RGBA image read back from the GPU, rows tightly packed, top row first.
    struct CapturedImage
    {
        uint32_t Width = 0;
        uint32_t Height = 0;
        std::vector<uint8_t> Pixels;

        [[nodiscard]] auto GetPixel(uint32_t x, uint32_t y) const -> glm::u8vec4;
    };

    namespace ImageCapture
    {
        // Copies an RGBA8 (UNORM or SRGB) image to the CPU. Waits for the GPU to go idle first, so everything already
        // submitted that writes the image is included; call it between frames, not while a frame is being recorded.
        [[nodiscard]] auto Capture(const Ref<Image>& image) -> std::optional<CapturedImage>;

        // Writes the image as a PNG; alpha is dropped unless `keepAlpha` is set.
        [[nodiscard]] auto WritePng(const CapturedImage& image, const std::filesystem::path& path, bool keepAlpha = false) -> bool;
    }
}
