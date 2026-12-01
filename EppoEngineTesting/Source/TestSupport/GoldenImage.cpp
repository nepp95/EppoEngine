#include "pch.h"

#include "TestSupport/GoldenImage.h"

#include "TestSupport/EppoTest.h"

#include "Core/Log.h"

#include <stb_image.h>

#include <algorithm>
#include <cstdlib>
#include <format>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Eppo::Testing
{
    namespace
    {
        // An 8-bit RGB image, which is what the reference PNGs hold: ImageCapture::WritePng drops alpha.
        struct ReferenceImage
        {
            uint32_t Width = 0;
            uint32_t Height = 0;
            std::vector<uint8_t> Pixels;
        };

        [[nodiscard]] auto LoadReference(const std::filesystem::path& path) -> std::optional<ReferenceImage>
        {
            int width = 0;
            int height = 0;
            int channels = 0;

            stbi_uc* pixels = stbi_load(path.string().c_str(), &width, &height, &channels, 3);
            if (!pixels)
                return std::nullopt;

            ReferenceImage image{
                .Width = static_cast<uint32_t>(width),
                .Height = static_cast<uint32_t>(height),
                .Pixels = std::vector<uint8_t>(pixels, pixels + static_cast<size_t>(width) * height * 3u),
            };

            stbi_image_free(pixels);
            return image;
        }

        // A checkout without `git lfs pull` holds small text pointers in place of the reference PNGs.
        [[nodiscard]] auto IsGitLfsPointer(const std::filesystem::path& path) -> bool
        {
            constexpr std::string_view header = "version https://git-lfs";

            std::ifstream file(path, std::ios::binary);
            if (!file)
                return false;

            std::string start(header.size(), '\0');
            file.read(start.data(), static_cast<std::streamsize>(start.size()));
            return file.gcount() == static_cast<std::streamsize>(header.size()) && start == header;
        }

        [[nodiscard]] auto IsUpdateRequested() -> bool
        {
            const char* update = std::getenv("EPPO_GOLDEN_UPDATE");
            return update != nullptr && std::string_view(update) != "0";
        }

        // Copies an 8-bit RGB image into the RGBA layout ImageCapture::WritePng expects.
        [[nodiscard]] auto ToCapturedImage(const ReferenceImage& image) -> CapturedImage
        {
            CapturedImage captured{
                .Width = image.Width,
                .Height = image.Height,
                .Pixels = std::vector<uint8_t>(static_cast<size_t>(image.Width) * image.Height * 4u, 255),
            };

            for (size_t i = 0; i < static_cast<size_t>(image.Width) * image.Height; i++)
                std::copy_n(
                    image.Pixels.begin() + static_cast<std::ptrdiff_t>(i * 3u), 3,
                    captured.Pixels.begin() + static_cast<std::ptrdiff_t>(i * 4u)
                );

            return captured;
        }
    }

    auto GoldenImageDirectory() -> std::filesystem::path
    {
        return EP_TEST_GOLDEN_DIR;
    }

    auto ExpectGoldenImage(const CapturedImage& actual, const std::string_view name, const GoldenImageTolerance& tolerance) -> void
    {
        const std::filesystem::path referencePath = GoldenImageDirectory() / std::format("{}.png", name);

        if (IsUpdateRequested())
        {
            EP_REQUIRE(ImageCapture::WritePng(actual, referencePath));
            Log::Info("Golden image '{}': updated reference '{}'.", name, referencePath.string());
            return;
        }

        const auto reference = LoadReference(referencePath);
        if (!reference)
        {
            // Only suggest regenerating when there is nothing to lose: an LFS pointer or an unreadable file stands in for a
            // real, tracked reference that an update would overwrite.
            if (IsGitLfsPointer(referencePath))
            {
                ADD_FAILURE() << "reference image '" << referencePath.string()
                              << "' is a Git LFS pointer, not a PNG; run `git lfs pull` to fetch the real reference.";
            }
            else if (std::filesystem::exists(referencePath))
            {
                ADD_FAILURE() << "could not decode reference image '" << referencePath.string() << "'.";
            }
            else
            {
                ADD_FAILURE() << "missing reference image '" << referencePath.string() << "'; run with EPPO_GOLDEN_UPDATE=1 to create it.";
            }

            return;
        }

        if (reference->Width != actual.Width || reference->Height != actual.Height)
        {
            ADD_FAILURE() << "reference is " << reference->Width << "x" << reference->Height << " but the render is " << actual.Width << "x"
                          << actual.Height;
            return;
        }

        double absoluteErrorSum = 0.0;
        double outlierPixels = 0.0;
        uint32_t maxChannelDelta = 0;

        ReferenceImage difference{
            .Width = actual.Width,
            .Height = actual.Height,
            .Pixels = std::vector<uint8_t>(static_cast<size_t>(actual.Width) * actual.Height * 3u),
        };

        for (size_t pixel = 0; pixel < static_cast<size_t>(actual.Width) * actual.Height; pixel++)
        {
            uint32_t pixelMaxDelta = 0;

            for (size_t channel = 0; channel < 3; channel++)
            {
                const int renderedChannel = actual.Pixels[pixel * 4u + channel];
                const int referenceChannel = reference->Pixels[pixel * 3u + channel];
                const uint32_t delta = static_cast<uint32_t>(std::abs(renderedChannel - referenceChannel));

                absoluteErrorSum += delta;
                pixelMaxDelta = std::max(pixelMaxDelta, delta);

                // Amplified so a small but real difference is visible in the diff image.
                difference.Pixels[pixel * 3u + channel] = static_cast<uint8_t>(std::min(255u, delta * 8u));
            }

            maxChannelDelta = std::max(maxChannelDelta, pixelMaxDelta);

            if (pixelMaxDelta > tolerance.OutlierDelta)
                outlierPixels += 1.0;
        }

        const double meanAbsoluteError = absoluteErrorSum / static_cast<double>(static_cast<size_t>(actual.Width) * actual.Height * 3u);
        const double outlierFraction = outlierPixels / static_cast<double>(static_cast<size_t>(actual.Width) * actual.Height);

        Log::Info(
            "Golden image '{}': mean absolute error {:.4f}, max channel delta {}, outlier fraction {:.5f}.", name, meanAbsoluteError,
            maxChannelDelta, outlierFraction
        );

        if (meanAbsoluteError <= tolerance.MaxMeanAbsoluteError && outlierFraction <= tolerance.MaxOutlierFraction)
            return;

        const std::filesystem::path actualPath = GoldenImageDirectory() / std::format("{}.actual.png", name);
        const std::filesystem::path differencePath = GoldenImageDirectory() / std::format("{}.diff.png", name);
        const CapturedImage differenceImage = ToCapturedImage(difference);

        if (!ImageCapture::WritePng(actual, actualPath) || !ImageCapture::WritePng(differenceImage, differencePath))
            Log::Error("Golden image '{}': could not write the actual and diff images.", name);

        ADD_FAILURE() << "golden image '" << name << "' changed: mean absolute error " << meanAbsoluteError << " (limit "
                      << tolerance.MaxMeanAbsoluteError << "), outlier fraction " << outlierFraction << " (limit "
                      << tolerance.MaxOutlierFraction << "). Wrote '" << actualPath.string() << "' and '" << differencePath.string()
                      << "'.";
    }
}
