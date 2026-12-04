#ifndef HYPERION_RENDERER_SAMPLINGPLAN_HPP
#define HYPERION_RENDERER_SAMPLINGPLAN_HPP

#include <algorithm>
#include <cstdint>

namespace hyperion {

struct SamplingPlan {
    std::uint32_t frameCount;
    std::uint32_t samplesPerDispatch;
};

/// Capture --spp N means N total samples, not N frames of N samples. Interactive
/// presentation traces one sample per logical frame so the shared accumulation pass can
/// publish partial results progressively; frameIndex * 1 preserves the global RNG sequence.
/// Experimental photon captures may share one map across `photonBatch` samples/pixel.
/// Zero is an invalid plan when the batch is zero, oversized, or does not divide the exact budget.
[[nodiscard]] constexpr SamplingPlan
samplingPlan(std::uint32_t requested, bool capture, std::uint32_t photonBatch = 1U) noexcept {
    const auto count = std::max(requested, 1U);
    if (!capture)
        return SamplingPlan{1U, 1U};
    if (photonBatch == 0U || photonBatch > count || count % photonBatch != 0U)
        return SamplingPlan{0U, 0U};
    return SamplingPlan{count / photonBatch, photonBatch};
}

} // namespace hyperion
#endif // HYPERION_RENDERER_SAMPLINGPLAN_HPP
