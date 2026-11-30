#include "pch.h"
#include "Renderer/ImageCapture.h"

#include "Renderer/DeviceManager.h"
#include "Renderer/Image.h"

#include <stb_image_write.h>

namespace Eppo
{
    auto CapturedImage::GetPixel(const uint32_t x, const uint32_t y) const -> glm::u8vec4
    {
        EP_ASSERT(x < Width && y < Height);
        const size_t offset = (static_cast<size_t>(y) * Width + x) * 4;
        return { Pixels[offset], Pixels[offset + 1], Pixels[offset + 2], Pixels[offset + 3] };
    }

    namespace ImageCapture
    {
        auto Capture(const Ref<Image>& image) -> std::optional<CapturedImage>
        {
            EP_PROFILE_FN("ImageCapture::Capture");

            if (!image)
                return std::nullopt;

            const nvrhi::TextureDesc& desc = image->GetTexture()->getDesc();
            if (desc.format != nvrhi::Format::RGBA8_UNORM && desc.format != nvrhi::Format::SRGBA8_UNORM)
            {
                Log::Error("ImageCapture only reads RGBA8 images; '{}' has another format.", desc.debugName);
                return std::nullopt;
            }

            if (desc.sampleCount > 1)
            {
                Log::Error("ImageCapture cannot read multisampled image '{}'; resolve it first.", desc.debugName);
                return std::nullopt;
            }

            nvrhi::IDevice* device = DeviceManager::Get()->GetDevice();
            if (!device->waitForIdle())
                return std::nullopt;

            // Mip 0 of the first slice, as a plain 2D texture, whatever the source is (array, cube, ...).
            nvrhi::TextureDesc stagingDesc = desc;
            stagingDesc.dimension = nvrhi::TextureDimension::Texture2D;
            stagingDesc.sampleCount = 1;
            stagingDesc.sampleQuality = 0;
            stagingDesc.depth = 1;
            stagingDesc.mipLevels = 1;
            stagingDesc.arraySize = 1;
            stagingDesc.isRenderTarget = false;
            stagingDesc.isUAV = false;
            stagingDesc.initialState = nvrhi::ResourceStates::CopyDest;
            stagingDesc.keepInitialState = true;
            stagingDesc.debugName = "Staging Image Capture";
            const nvrhi::StagingTextureHandle staging = device->createStagingTexture(stagingDesc, nvrhi::CpuAccessMode::Read);
            if (!staging)
                return std::nullopt;

            const nvrhi::CommandListHandle commandList = device->createCommandList();
            commandList->open();
            commandList->copyTexture(staging, nvrhi::TextureSlice(), image->GetTexture(), nvrhi::TextureSlice());
            commandList->close();
            device->executeCommandList(commandList);

            if (!device->waitForIdle())
                return std::nullopt;

            size_t rowPitch = 0;

            const auto* mapped = static_cast<const uint8_t*>(
                device->mapStagingTexture(staging, nvrhi::TextureSlice(), nvrhi::CpuAccessMode::Read, &rowPitch)
            );

            if (!mapped)
                return std::nullopt;

            CapturedImage captured{ .Width = desc.width, .Height = desc.height };
            const size_t rowSize = static_cast<size_t>(desc.width) * 4;
            captured.Pixels.resize(rowSize * desc.height);

            for (uint32_t y = 0; y < desc.height; y++)
                std::memcpy(captured.Pixels.data() + y * rowSize, mapped + y * rowPitch, rowSize);

            device->unmapStagingTexture(staging);
            return captured;
        }

        auto WritePng(const CapturedImage& image, const std::filesystem::path& path, const bool keepAlpha) -> bool
        {
            EP_PROFILE_FN("ImageCapture::WritePng");

            if (image.Width == 0 || image.Height == 0 || image.Pixels.size() != static_cast<size_t>(image.Width) * image.Height * 4)
                return false;

            if (path.has_parent_path())
            {
                std::error_code error;
                std::filesystem::create_directories(path.parent_path(), error);
            }

            // Written through a stream opened on the path itself: stb's own fopen would go through the ANSI code page on
            // Windows and fail on non-ASCII paths.
            std::ofstream file(path, std::ios::binary);
            if (!file)
                return false;

            const auto writeToStream = [](void* context, void* data, const int size) -> void
            {
                static_cast<std::ofstream*>(context)->write(static_cast<const char*>(data), size);
            };

            const auto width = static_cast<int>(image.Width);
            const auto height = static_cast<int>(image.Height);
            bool written = false;

            if (keepAlpha)
            {
                written = stbi_write_png_to_func(writeToStream, &file, width, height, 4, image.Pixels.data(), width * 4) != 0;
            }
            else
            {
                std::vector<uint8_t> rgb(static_cast<size_t>(image.Width) * image.Height * 3);

                for (size_t i = 0, pixelCount = static_cast<size_t>(image.Width) * image.Height; i < pixelCount; i++)
                    std::memcpy(rgb.data() + i * 3, image.Pixels.data() + i * 4, 3);

                written = stbi_write_png_to_func(writeToStream, &file, width, height, 3, rgb.data(), width * 3) != 0;
            }

            return written && file.good();
        }
    }
}
