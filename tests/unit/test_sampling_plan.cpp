#include <cstdint>
#include <gtest/gtest.h>

#include "hyperion/renderer/SamplingPlan.hpp"

TEST(SamplingPlan, CaptureUsesExactlyRequestedSamples) {
    for (std::uint32_t requested : {1U, 4U, 64U, 256U}) {
        const auto plan = hyperion::samplingPlan(requested, true);
        EXPECT_EQ(plan.frameCount, requested);
        EXPECT_EQ(plan.samplesPerDispatch, 1U);
        EXPECT_EQ(static_cast<std::uint64_t>(plan.frameCount) * plan.samplesPerDispatch, requested);
    }
}

TEST(SamplingPlan, InteractiveUsesOneSamplePerProgressiveFrame) {
    for (std::uint32_t requested : {1U, 4U, 64U, 256U}) {
        const auto plan = hyperion::samplingPlan(requested, false);
        EXPECT_EQ(plan.frameCount, 1U);
        EXPECT_EQ(plan.samplesPerDispatch, 1U);
    }
}

TEST(SamplingPlan, ZeroRequestClampsToOneSample) {
    for (bool capture : {false, true}) {
        const auto plan = hyperion::samplingPlan(0U, capture);
        EXPECT_EQ(plan.frameCount, 1U);
        EXPECT_EQ(plan.samplesPerDispatch, 1U);
    }
}

TEST(SamplingPlan, PhotonBatchesPreserveTheExactCameraSampleBudget) {
    for (std::uint32_t batch : {1U, 2U, 4U, 8U, 16U}) {
        const auto plan = hyperion::samplingPlan(4096U, true, batch);
        ASSERT_EQ(plan.frameCount, 4096U / batch);
        ASSERT_EQ(plan.samplesPerDispatch, batch);
        EXPECT_EQ(static_cast<std::uint64_t>(plan.frameCount) * plan.samplesPerDispatch, 4096U);
    }
}

TEST(SamplingPlan, PhotonBatchRejectsZeroNonDivisibleAndOversizedBudgets) {
    for (std::uint32_t batch : {0U, 3U, 16U}) {
        const auto plan = hyperion::samplingPlan(8U, true, batch);
        EXPECT_EQ(plan.frameCount, 0U);
        EXPECT_EQ(plan.samplesPerDispatch, 0U);
    }
}
