#pragma once

#include "Core/Base.h"
#include "Renderer/ImageCapture.h"

#include <filesystem>
#include <string_view>

namespace Eppo::Testing
{
    // How far an image may differ from its reference and still pass. Deltas are 8-bit code values.
    struct GoldenImageTolerance
    {
        double MaxMeanAbsoluteError = 1.0; // average per-channel difference over the whole image
        uint32_t OutlierDelta = 8; // a pixel is an outlier when any of its channels is off by more than this
        double MaxOutlierFraction = 0.002; // share of outlier pixels that is still acceptable
    };

    // Directory holding the checked-in reference images (EppoEngineTesting/TestData/GoldenImages).
    [[nodiscard]] auto GoldenImageDirectory() -> std::filesystem::path;

    // Compares `actual` with the reference image for `name`. On a mismatch this writes `<name>.actual.png` and
    // `<name>.diff.png` next to the reference and fails. EPPO_GOLDEN_UPDATE=1 rewrites the reference instead of
    // comparing it, which is how the images are regenerated after an intended change.
    auto ExpectGoldenImage(const CapturedImage& actual, std::string_view name, const GoldenImageTolerance& tolerance) -> void;
}
