#include "TestSupport/EppoTest.h"
#include "TestSupport/AppHarness.h"
#include "TestSupport/TempDir.h"

#include "Renderer/DeviceManager.h"
#include "Renderer/Image.h"
#include "Renderer/ImageCapture.h"

#include <stb_image.h>

using namespace Eppo;

namespace
{
    // An RGBA8 render target cleared to `color`.
    auto MakeClearedImage(const uint32_t width, const uint32_t height, const glm::vec4& color) -> Ref<Image>
    {
        const Ref<Image> image = Image::Create(
            ImageSpecification{
                .ImageFormat = nvrhi::Format::RGBA8_UNORM,
                .Width = width,
                .Height = height,
                .IsRenderTarget = true,
                .DebugName = "Test Image Capture",
            }
        );

        nvrhi::IDevice* device = DeviceManager::Get()->GetDevice();

        const nvrhi::CommandListHandle commandList = device->createCommandList();
        commandList->open();
        commandList->clearTextureFloat(image->GetTexture(), nvrhi::AllSubresources, nvrhi::Color(color.r, color.g, color.b, color.a));
        commandList->close();
        device->executeCommandList(commandList);
        EP_REQUIRE(device->waitForIdle());
        return image;
    }
}

TEST(Renderer, ImageCapture_ReadsBackPixelsAndWritesPng)
{
    if (!Testing::AppHarness::IsAvailable())
        return;

    constexpr uint32_t width = 7; // odd sizes catch row-pitch mistakes
    constexpr uint32_t height = 5;
    const Ref<Image> image = MakeClearedImage(width, height, glm::vec4(1.0f, 0.5f, 0.0f, 1.0f));

    const auto captured = ImageCapture::Capture(image);
    EP_REQUIRE(captured.has_value());
    EXPECT_EQ(width, captured->Width);
    EXPECT_EQ(height, captured->Height);
    ASSERT_EQ(static_cast<size_t>(width) * height * 4, captured->Pixels.size());

    for (uint32_t y = 0; y < height; y++)
    {
        for (uint32_t x = 0; x < width; x++)
        {
            const glm::u8vec4 pixel = captured->GetPixel(x, y);
            EXPECT_EQ(255, pixel.r);
            EXPECT_NEAR(128, pixel.g, 1);
            EXPECT_EQ(0, pixel.b);
            EXPECT_EQ(255, pixel.a);
        }
    }

    const Testing::TempDir dir;
    const auto path = dir.File("nested/capture.png");
    ASSERT_TRUE(ImageCapture::WritePng(*captured, path));

    int loadedWidth = 0;
    int loadedHeight = 0;
    int channels = 0;
    stbi_uc* loaded = stbi_load(path.string().c_str(), &loadedWidth, &loadedHeight, &channels, 0);
    ASSERT_NE(nullptr, loaded);
    EXPECT_EQ(static_cast<int>(width), loadedWidth);
    EXPECT_EQ(static_cast<int>(height), loadedHeight);
    EXPECT_EQ(3, channels);
    EXPECT_EQ(captured->Pixels[0], loaded[0]);
    EXPECT_EQ(captured->Pixels[1], loaded[1]);
    EXPECT_EQ(captured->Pixels[2], loaded[2]);
    stbi_image_free(loaded);
}

TEST(Renderer, ImageCapture_ReadsFirstFaceOfCubemap)
{
    if (!Testing::AppHarness::IsAvailable())
        return;

    const Ref<Image> cube = Image::Create(
        ImageSpecification{
            .ImageFormat = nvrhi::Format::RGBA8_UNORM,
            .Width = 4,
            .Height = 4,
            .IsCubemap = true,
            .IsRenderTarget = true,
            .DebugName = "Test Image Capture Cube",
        }
    );

    nvrhi::IDevice* device = DeviceManager::Get()->GetDevice();
    const nvrhi::CommandListHandle commandList = device->createCommandList();
    commandList->open();
    commandList->clearTextureFloat(cube->GetTexture(), nvrhi::AllSubresources, nvrhi::Color(0.0f, 1.0f, 0.0f, 1.0f));
    commandList->close();
    device->executeCommandList(commandList);
    EP_REQUIRE(device->waitForIdle());

    const auto captured = ImageCapture::Capture(cube);
    EP_REQUIRE(captured.has_value());
    EXPECT_EQ(4u, captured->Width);
    EXPECT_EQ(4u, captured->Height);
    EXPECT_EQ(glm::u8vec4(0, 255, 0, 255), captured->GetPixel(3, 3));
}

TEST(Renderer, ImageCapture_RejectsNonRgba8Images)
{
    if (!Testing::AppHarness::IsAvailable())
        return;

    const Ref<Image> hdr = Image::Create(
        ImageSpecification{
            .ImageFormat = nvrhi::Format::RGBA16_FLOAT,
            .Width = 4,
            .Height = 4,
            .IsRenderTarget = true,
            .DebugName = "Test Image Capture HDR",
        }
    );

    EXPECT_FALSE(ImageCapture::Capture(hdr).has_value());
    EXPECT_FALSE(ImageCapture::Capture(nullptr).has_value());
    EXPECT_FALSE(ImageCapture::WritePng(CapturedImage{}, std::filesystem::temp_directory_path() / "eppo-empty.png"));
}
