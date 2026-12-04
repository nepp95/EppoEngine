#include "pch.h"
#include "Renderer/Image.h"

#include "Core/Application.h"
#include "Renderer/DescriptorManager.h"
#include "Renderer/DeviceManager.h"
#include "Renderer/GpuMemoryTracker.h"
#include "Renderer/Renderer.h"
#include "Renderer/TextureCache.h"
#include "Renderer/TextureCompression.h"

#include <stb_image.h>
#include <stb_image_resize2.h>

namespace Eppo
{
    namespace
    {
        auto GenerateNormalMip(const ImageMipData& source, ImageMipData& destination) -> void
        {
            const auto* sourcePixels = source.Pixels.Data();
            auto* destinationPixels = destination.Pixels.Data();

            for (uint32_t y = 0; y < destination.Height; y++)
            {
                for (uint32_t x = 0; x < destination.Width; x++)
                {
                    glm::vec3 normalSum(0.0f);
                    uint32_t alphaSum = 0;
                    uint32_t sampleCount = 0;

                    const uint32_t sourceYEnd = glm::min(source.Height, y * 2 + 2);
                    const uint32_t sourceXEnd = glm::min(source.Width, x * 2 + 2);
                    for (uint32_t sourceY = y * 2; sourceY < sourceYEnd; sourceY++)
                    {
                        for (uint32_t sourceX = x * 2; sourceX < sourceXEnd; sourceX++)
                        {
                            const uint32_t sourceOffset = sourceY * source.RowPitch + sourceX * 4;
                            normalSum +=
                                glm::vec3(sourcePixels[sourceOffset], sourcePixels[sourceOffset + 1], sourcePixels[sourceOffset + 2]) /
                                    127.5f -
                                1.0f;
                            alphaSum += sourcePixels[sourceOffset + 3];
                            sampleCount++;
                        }
                    }

                    const glm::vec3 normal = glm::dot(normalSum, normalSum) > std::numeric_limits<float>::epsilon()
                        ? glm::normalize(normalSum)
                        : glm::vec3(0.0f, 0.0f, 1.0f);
                    const glm::vec3 encoded = glm::round(glm::clamp(normal * 0.5f + 0.5f, 0.0f, 1.0f) * 255.0f);
                    const uint32_t destinationOffset = y * destination.RowPitch + x * 4;
                    destinationPixels[destinationOffset] = static_cast<uint8_t>(encoded.r);
                    destinationPixels[destinationOffset + 1] = static_cast<uint8_t>(encoded.g);
                    destinationPixels[destinationOffset + 2] = static_cast<uint8_t>(encoded.b);
                    destinationPixels[destinationOffset + 3] = static_cast<uint8_t>(alphaSum / sampleCount);
                }
            }
        }

        auto GenerateMipChain(ImageTaskResult& result, const MipGenerationMode mipMode) -> void
        {
            if (mipMode == MipGenerationMode::None)
                return;

            EP_ASSERT(!result.IsHdr, "Runtime mip generation currently supports RGBA8 images only!");
            EP_ASSERT(!result.Mips.empty());

            while (result.Mips.back().Width > 1 || result.Mips.back().Height > 1)
            {
                const ImageMipData& source = result.Mips.back();
                const uint32_t width = glm::max(1u, source.Width / 2);
                const uint32_t height = glm::max(1u, source.Height / 2);

                ImageMipData destination{
                    .Pixels = ScopedBuffer(static_cast<uint64_t>(width) * height * 4),
                    .Width = width,
                    .Height = height,
                    .RowPitch = width * 4,
                };

                if (mipMode == MipGenerationMode::NormalMap)
                {
                    GenerateNormalMip(source, destination);
                }
                else
                {
                    unsigned char* resizeResult = nullptr;
                    if (mipMode == MipGenerationMode::ColorSRGB)
                    {
                        resizeResult = stbir_resize_uint8_srgb(
                            source.Pixels.Data(), static_cast<int>(source.Width), static_cast<int>(source.Height),
                            static_cast<int>(source.RowPitch), destination.Pixels.Data(), static_cast<int>(destination.Width),
                            static_cast<int>(destination.Height), static_cast<int>(destination.RowPitch), STBIR_RGBA
                        );
                    }
                    else
                    {
                        resizeResult = stbir_resize_uint8_linear(
                            source.Pixels.Data(), static_cast<int>(source.Width), static_cast<int>(source.Height),
                            static_cast<int>(source.RowPitch), destination.Pixels.Data(), static_cast<int>(destination.Width),
                            static_cast<int>(destination.Height), static_cast<int>(destination.RowPitch), STBIR_RGBA_NO_AW
                        );
                    }
                    EP_ASSERT(resizeResult != nullptr, "Failed to generate image mip!");
                }

                result.Mips.emplace_back(std::move(destination));
            }
        }
    }

    Image::Image(const ImageSpecification& spec)
        : m_Specification(spec), m_Width(spec.Width), m_Height(spec.Height)
    {
        EP_ASSERT(spec.ArraySize > 0);

        const auto& dm = DeviceManager::Get();
        const auto device = dm->GetDevice();

        EP_ASSERT(spec.Depth == 1 || (!spec.IsCubemap && spec.ArraySize == 1), "Volume textures cannot be arrays or cube maps.");

        auto dimension = nvrhi::TextureDimension::Texture2D;

        if (spec.Depth > 1)
            dimension = nvrhi::TextureDimension::Texture3D;

        if (spec.IsCubemap)
            dimension = spec.ArraySize > 6 ? nvrhi::TextureDimension::TextureCubeArray : nvrhi::TextureDimension::TextureCube;
        if (!spec.IsCubemap && spec.ArraySize > 1)
            dimension = nvrhi::TextureDimension::Texture2DArray;

        const nvrhi::TextureDesc textureDesc{
            .width = m_Width,
            .height = m_Height,
            .depth = spec.Depth,
            .arraySize = spec.IsCubemap ? glm::max(spec.ArraySize, 6u) : spec.ArraySize,
            .mipLevels = spec.MipLevels,
            .format = spec.ImageFormat,
            .dimension = dimension,
            .debugName = spec.DebugName,
            .isRenderTarget = spec.IsRenderTarget,
            .isUAV = spec.IsStorage,
            .initialState = spec.InitialState,
            .keepInitialState = spec.AutomaticStateTracking,
        };

        m_Texture = GpuMemoryTracker::Track(device->createTexture(textureDesc));
        m_MipLevels = m_Texture->getDesc().mipLevels;
        m_Stride = GetStride(m_Texture->getDesc().format);
        IsLoaded.store(true, std::memory_order_release);
    }

    Image::Image(const ImageSpecification& spec, void* existingImage)
        : m_Specification(spec), m_Width(spec.Width), m_Height(spec.Height)
    {
        const auto& dm = DeviceManager::Get();
        const auto device = dm->GetDevice();

        const nvrhi::TextureDesc textureDesc{
            .width = m_Width,
            .height = m_Height,
            .format = spec.ImageFormat,
            .debugName = spec.DebugName,
            .isRenderTarget = spec.IsRenderTarget,
            .initialState = spec.InitialState,
            .keepInitialState = spec.AutomaticStateTracking,
        };

        switch (dm->GetParams().API)
        {
            case RendererAPI::Vulkan:
                m_Texture = device->createHandleForNativeTexture(nvrhi::ObjectTypes::VK_Image, nvrhi::Object(existingImage), textureDesc);
                break;
            case RendererAPI::DX12:
                m_Texture =
                    device->createHandleForNativeTexture(nvrhi::ObjectTypes::D3D12_Resource, nvrhi::Object(existingImage), textureDesc);
                break;
            default:
                EP_ASSERT(false, "Unsupported renderer api!");
        }

        m_MipLevels = m_Texture->getDesc().mipLevels;
        m_Stride = GetStride(m_Texture->getDesc().format);
        IsLoaded.store(true, std::memory_order_release);
    }

    auto Image::SetData(const void* data, uint64_t size, const nvrhi::CommandListHandle& cmdList) -> void
    {
        EP_PROFILE_FN("Image::SetData");
        EP_ASSERT(m_Stride > 0);

        const auto device = DeviceManager::Get()->GetDevice();
        const auto cmd = cmdList ? cmdList : device->createCommandList();

        if (!cmdList)
            cmd->open();

        cmd->writeTexture(m_Texture, 0, 0, data, m_Stride);

        if (!cmdList)
        {
            cmd->close();
            device->executeCommandList(cmd);
        }
    }

    auto Image::DecodeToRGBA8(const std::filesystem::path& path, uint32_t& outWidth, uint32_t& outHeight) -> Buffer
    {
        EP_PROFILE_FN("Image::DecodeToRGBA8");

        int width = 0, height = 0, channels = 0;
        stbi_uc* pixels = stbi_load(path.string().c_str(), &width, &height, &channels, STBI_rgb_alpha);
        if (!pixels)
        {
            Log::Error("Failed to decode image '{}': {}", path, stbi_failure_reason());
            outWidth = 0;
            outHeight = 0;
            return {};
        }

        outWidth = static_cast<uint32_t>(width);
        outHeight = static_cast<uint32_t>(height);

        // Copy into an engine-owned Buffer so the caller frees with delete[] (via
        // Buffer::Release) rather than needing stbi_image_free.
        const Buffer buffer = Buffer::Copy(pixels, static_cast<uint64_t>(width) * static_cast<uint64_t>(height) * 4);
        stbi_image_free(pixels);
        return buffer;
    }

    auto Image::CalculateMipLevels(const uint32_t width, const uint32_t height) -> uint32_t
    {
        EP_ASSERT(width > 0 && height > 0);
        const uint32_t mipLevels =
            1 + static_cast<uint32_t>(glm::floor(glm::log2(glm::max(static_cast<float>(width), static_cast<float>(height)))));
        EP_ASSERT(mipLevels > 0);
        return mipLevels;
    }

    auto Image::GetMipWidth(const uint32_t mipLevel) const -> uint32_t
    {
        EP_ASSERT(mipLevel < m_MipLevels);
        return glm::max(1u, m_Width >> mipLevel);
    }

    auto Image::GetMipHeight(const uint32_t mipLevel) const -> uint32_t
    {
        EP_ASSERT(mipLevel < m_MipLevels);
        return glm::max(1u, m_Height >> mipLevel);
    }

    auto Image::IsDepthImage() const -> bool
    {
        return m_Specification.ImageFormat == nvrhi::Format::D16 || m_Specification.ImageFormat == nvrhi::Format::D24S8 ||
            m_Specification.ImageFormat == nvrhi::Format::D32 || m_Specification.ImageFormat == nvrhi::Format::D32S8;
    }

    auto Image::RegisterBindlessIndex(const nvrhi::TextureSubresourceSet& subresources) -> uint32_t
    {
        const auto resolved = subresources.resolve(m_Texture->getDesc(), false);
        if (m_BindlessHandles.contains(resolved))
            return m_BindlessHandles.at(resolved)->GetIndexInHeap();

        const auto& descriptorManager = DeviceManager::Get()->GetRenderer()->GetDescriptorManager();
        m_BindlessHandles.emplace(resolved, CreateRef<BindlessHandle>(descriptorManager->Register(shared_from_this(), resolved)));

        return m_BindlessHandles.at(resolved)->GetIndexInHeap();
    }

    auto Image::GetBindlessIndex(const nvrhi::TextureSubresourceSet& subresources) -> uint32_t
    {
        const auto resolved = subresources.resolve(m_Texture->getDesc(), false);
        if (m_BindlessHandles.contains(resolved))
            return m_BindlessHandles.at(resolved)->GetIndexInHeap();

        return RegisterBindlessIndex(subresources);
    }

    auto Image::GetBindlessStorageIndex(const uint32_t mipLevel) -> uint32_t
    {
        EP_ASSERT(m_Specification.IsStorage, "Image was not created with storage (UAV) access.");
        EP_ASSERT(mipLevel < m_MipLevels);

        if (const auto it = m_BindlessStorageHandles.find(mipLevel); it != m_BindlessStorageHandles.end())
            return it->second->GetIndexInHeap();

        const auto& descriptorManager = DeviceManager::Get()->GetRenderer()->GetDescriptorManager();
        const auto handle = CreateRef<BindlessHandle>(descriptorManager->RegisterStorage(shared_from_this(), mipLevel));
        m_BindlessStorageHandles.emplace(mipLevel, handle);
        return handle->GetIndexInHeap();
    }

    auto Image::GetStorageDimension() const -> nvrhi::TextureDimension
    {
        switch (m_Texture->getDesc().dimension)
        {
            case nvrhi::TextureDimension::TextureCube:
            case nvrhi::TextureDimension::TextureCubeArray:
            case nvrhi::TextureDimension::Texture2DArray:
                return nvrhi::TextureDimension::Texture2DArray;
            default:
                return m_Texture->getDesc().dimension;
        }
    }

    auto Image::GenerateFallbackImage() -> Ref<Image>
    {
        EP_PROFILE_FN("Image::GenerateFallbackImage");

        constexpr uint32_t imageSize = 16;
        ScopedBuffer buffer(imageSize * imageSize * 4);

        for (uint32_t y = 0; y < imageSize; y++)
        {
            for (uint32_t x = 0; x < imageSize; x++)
            {
                const bool magenta = ((x / 2) + (y / 2)) % 2 == 0;
                uint8_t* p = buffer.Data() + (y * imageSize + x) * 4;
                p[0] = magenta ? 255 : 0;
                p[1] = 0;
                p[2] = magenta ? 255 : 0;
                p[3] = 255;
            }
        }

        const ImageSpecification spec{
            .ImageFormat = nvrhi::Format::SRGBA8_UNORM,
            .Width = imageSize,
            .Height = imageSize,
            .DebugName = "Fallback Image",
        };

        auto image = Image::Create(spec);
        image->SetData(buffer.Data(), buffer.Size());
        image->RegisterBindlessIndex();

        return image;
    }

    auto Image::Create(const ImageSpecification& spec) -> Ref<Image>
    {
        EP_PROFILE_FN("Image::Create");
        return Ref<Image>(new Image(spec));
    }

    auto Image::Create(const ImageSpecification& spec, void* existingImage) -> Ref<Image>
    {
        EP_PROFILE_FN("Image::Create");
        return Ref<Image>(new Image(spec, existingImage));
    }

    auto Image::Create(const ImageSpecification& spec, const ImageSource& source, const nvrhi::CommandListHandle& cmdList) -> Ref<Image>
    {
        EP_PROFILE_FN("Image::Create");
        EP_ASSERT(!spec.IsCubemap);
        EP_ASSERT(spec.ArraySize == 1);

        auto image = Ref<Image>(new Image());
        image->m_Specification = spec;

        const auto* sourcePath = std::get_if<std::filesystem::path>(&source);
        const auto* sourceBuffer = std::get_if<Buffer>(&source);
        EP_ASSERT(sourcePath || sourceBuffer);

        ImageSource taskSource = sourcePath ? ImageSource(*sourcePath) : ImageSource(Buffer::Copy(*sourceBuffer));
        const auto& threadPool = Application::Get().GetThreadPool();
        auto result = CreateRef<TaskResult<ImageTaskResult>>();

        image->m_LoadTaskId = threadPool->QueueTask(
            [result, taskSource, format = spec.ImageFormat, mipMode = spec.MipMode, debugName = spec.DebugName]()
            {
                ImageTaskResult taskResult;
                LoadImageData(taskSource, format, mipMode, debugName, taskResult);
                if (!taskResult.Mips.empty())
                    result->emplace(std::move(taskResult));
            },
            [image, result, taskSource, cmdList](const TaskStatus status) mutable
            {
                if (auto* buffer = std::get_if<Buffer>(&taskSource))
                    buffer->Release();

                if (status != TaskStatus::Completed || !result->has_value())
                    return;

                Renderer::Submit(
                    [image, result, cmdList]()
                    {
                        const auto& taskResult = result->value();
                        EP_ASSERT(!taskResult.Mips.empty());
                        image->m_Width = taskResult.Mips.front().Width;
                        image->m_Height = taskResult.Mips.front().Height;
                        image->m_Specification.Width = image->m_Width;
                        image->m_Specification.Height = image->m_Height;
                        image->m_Specification.MipLevels = static_cast<uint32_t>(taskResult.Mips.size());
                        image->m_Specification.ImageFormat = taskResult.Format;

                        const auto device = DeviceManager::Get()->GetDevice();
                        const nvrhi::TextureDesc textureDesc{
                            .width = image->m_Specification.Width,
                            .height = image->m_Specification.Height,
                            .mipLevels = image->m_Specification.MipLevels,
                            .format = image->m_Specification.ImageFormat,
                            .debugName = image->m_Specification.DebugName,
                            .isRenderTarget = image->m_Specification.IsRenderTarget,
                            .initialState = image->m_Specification.InitialState,
                            .keepInitialState = image->m_Specification.AutomaticStateTracking,
                        };

                        image->m_Texture = GpuMemoryTracker::Track(device->createTexture(textureDesc));
                        image->m_MipLevels = image->m_Texture->getDesc().mipLevels;
                        image->m_Stride = image->GetStride(image->m_Texture->getDesc().format);

                        const auto commandList = cmdList ? cmdList : device->createCommandList();
                        commandList->open();
                        commandList->beginTrackingTextureState(image->m_Texture, nvrhi::AllSubresources, nvrhi::ResourceStates::Common);
                        for (uint32_t mip = 0; mip < taskResult.Mips.size(); mip++)
                        {
                            const auto& mipData = taskResult.Mips[mip];
                            commandList->writeTexture(image->m_Texture, 0, mip, mipData.Pixels.Data(), mipData.RowPitch);
                        }
                        commandList->setPermanentTextureState(image->m_Texture, nvrhi::ResourceStates::ShaderResource);
                        commandList->commitBarriers();
                        commandList->close();

                        if (!cmdList)
                        {
                            device->executeCommandList(commandList);
                            image->IsLoaded.store(true, std::memory_order_release);
                        }
                    }
                );
            }
        );

        return image;
    }

    auto Image::LoadImageData(
        const ImageSource& source, const nvrhi::Format requestedFormat, const MipGenerationMode mipMode, const std::string& debugName,
        ImageTaskResult& result
    ) -> void
    {
        EP_PROFILE_FN("Image::LoadImageData");

        const auto* path = std::get_if<std::filesystem::path>(&source);
        const auto* buffer = std::get_if<Buffer>(&source);
        EP_ASSERT(path || buffer);

        // Read the encoded file up front: the cache key hashes these bytes, and stb decodes from memory either way.
        std::vector<char> fileBytes;
        Buffer encoded;

        if (path)
        {
            fileBytes = FS::ReadBytes(*path);
            encoded = Buffer(reinterpret_cast<uint8_t*>(fileBytes.data()), fileBytes.size());
        }
        else
        {
            encoded = *buffer;
        }

        if (encoded.Data == nullptr || encoded.Size == 0)
        {
            Log::Error("Failed to read image '{}'", debugName);
            return;
        }

        if (!TextureCompression::IsBlockCompressed(requestedFormat))
        {
            if (DecodeImageData(encoded, mipMode, result))
                result.Format = requestedFormat != nvrhi::Format::UNKNOWN ? requestedFormat : SelectFormat(result.Channels, result.IsHdr);
            return;
        }

        EP_ASSERT(TextureCompression::IsEncodable(requestedFormat), "Image requested a BC format the encoder does not support!");

        // HDR sources are not compressed (no BC6H encoder): keep the float, single-mip path.
        if (stbi_is_hdr_from_memory(encoded.Data, static_cast<int>(encoded.Size)) != 0)
        {
            if (DecodeImageData(encoded, MipGenerationMode::None, result))
                result.Format = SelectFormat(result.Channels, true);
            return;
        }

        const bool cacheEnabled = TextureCache::IsEnabled();
        const uint64_t cacheKey =
            cacheEnabled ? TextureCache::ComputeKey(std::span<const uint8_t>(encoded.Data, encoded.Size), requestedFormat, mipMode) : 0;
        if (cacheEnabled && TextureCache::TryLoad(cacheKey, result))
            return;

        if (!DecodeImageData(encoded, mipMode, result))
            return;

        const nvrhi::Format fallbackFormat = TextureCompression::GetUncompressedFallback(requestedFormat);

        // Encoding is too slow to repeat on every load, so without a cache to keep the result the texture stays uncompressed.
        if (!cacheEnabled)
        {
            result.Format = fallbackFormat;
            return;
        }

        const ImageMipData& topMip = result.Mips.front();
        if (!TextureCompression::CanCompress(topMip.Width, topMip.Height))
        {
            Log::Warn("Image '{}' is {}x{}, not a multiple of 4; loading it uncompressed.", debugName, topMip.Width, topMip.Height);
            result.Format = fallbackFormat;
            return;
        }

        const auto encodeStart = std::chrono::steady_clock::now();
        result = TextureCompression::CompressMipChain(result, requestedFormat);
        const auto encodeMilliseconds =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - encodeStart).count();

        TextureCache::Store(cacheKey, result);
        Log::Info(
            "Compressed image '{}' ({}x{}, {} mips) to {} in {} ms", debugName, result.Mips.front().Width, result.Mips.front().Height,
            result.Mips.size(), nvrhi::getFormatInfo(requestedFormat).name, encodeMilliseconds
        );
    }

    auto Image::DecodeImageData(const Buffer& encoded, const MipGenerationMode mipMode, ImageTaskResult& result) -> bool
    {
        EP_PROFILE_FN("Image::DecodeImageData");

        int width = 0;
        int height = 0;
        int channels = 0;
        void* decodedData = nullptr;

        const bool isHdr = stbi_is_hdr_from_memory(encoded.Data, static_cast<int>(encoded.Size)) != 0;
        if (isHdr)
            decodedData = stbi_loadf_from_memory(encoded.Data, static_cast<int>(encoded.Size), &width, &height, &channels, STBI_rgb_alpha);
        else
            decodedData = stbi_load_from_memory(encoded.Data, static_cast<int>(encoded.Size), &width, &height, &channels, STBI_rgb_alpha);
        channels = 4;

        if (!decodedData)
        {
            Log::Error("Failed to decode image: {}", stbi_failure_reason());
            return false;
        }

        const uint64_t pixelSize = isHdr ? sizeof(float) : sizeof(uint8_t);
        Buffer pixels = Buffer::Copy(
            static_cast<uint8_t*>(decodedData),
            static_cast<uint64_t>(width) * static_cast<uint64_t>(height) * static_cast<uint64_t>(channels) * pixelSize
        );
        stbi_image_free(decodedData);

        result.Mips.emplace_back(
            ImageMipData{
                .Pixels = ScopedBuffer(std::move(pixels)),
                .Width = static_cast<uint32_t>(width),
                .Height = static_cast<uint32_t>(height),
                .RowPitch = static_cast<uint32_t>(width) * static_cast<uint32_t>(channels) * static_cast<uint32_t>(pixelSize),
            }
        );
        result.Channels = static_cast<uint32_t>(channels);
        result.IsHdr = isHdr;
        GenerateMipChain(result, isHdr ? MipGenerationMode::None : mipMode);
        return true;
    }

    auto Image::SelectFormat(const uint32_t channels, const bool isHdr) -> nvrhi::Format
    {
        auto format = nvrhi::Format::UNKNOWN;

        if (isHdr)
        {
            if (channels == 3 || channels == 4)
                format = nvrhi::Format::RGBA32_FLOAT;
        }
        else
        {
            if (channels == 3 || channels == 4)
                format = nvrhi::Format::SRGBA8_UNORM;
        }

        EP_ASSERT(format != nvrhi::Format::UNKNOWN);
        return format;
    }

    auto Image::GetStride(const nvrhi::Format format) const -> uint32_t
    {
        return TextureCompression::GetRowPitch(format, m_Width);
    }
}
