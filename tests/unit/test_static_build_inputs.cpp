// Unit tests — the release/keep policy of the static build inputs (hyperion/scene/Scene.hpp):
// HYPERION_STATIC_HOST_MESH_DATA and HYPERION_STATIC_MESH_LOCAL_BUFFERS keep what the
// default releases. Pure CPU: nothing here touches Vulkan.

#include <cstdint>
#include <gtest/gtest.h>
#include <optional>
#include <string>

#include "hyperion/scene/Scene.hpp"

namespace {

[[nodiscard]] std::optional<std::string> text(const char* raw) {
    return raw == nullptr ? std::nullopt : std::optional<std::string>{raw};
}

} // namespace

TEST(KeepToggleParser, ZeroOrKeepKeepsAndAnythingElseReleases) {
    using hyperion::parseKeepToggle;
    // Unset and empty: the default (release), nothing was asked for.
    EXPECT_FALSE(parseKeepToggle(std::nullopt).valid);
    EXPECT_FALSE(parseKeepToggle(std::nullopt).value);
    EXPECT_FALSE(parseKeepToggle(text("")).valid);
    EXPECT_FALSE(parseKeepToggle(text("")).value);
    // The two spellings that keep.
    EXPECT_TRUE(parseKeepToggle(text("0")).valid);
    EXPECT_TRUE(parseKeepToggle(text("0")).value);
    EXPECT_TRUE(parseKeepToggle(text("keep")).valid);
    EXPECT_TRUE(parseKeepToggle(text("keep")).value);
    // Anything else releases and is reported, as Theia's THEIA_STATIC_HOST_MESH_DATA does.
    for (const char* raw : {"1", "release", "KEEP", "Keep", "0 ", " true", "false", "yes"}) {
        EXPECT_FALSE(parseKeepToggle(text(raw)).valid) << raw;
        EXPECT_FALSE(parseKeepToggle(text(raw)).value) << raw;
    }
}

TEST(StaticBuildInputsPolicy, TheDefaultReleasesBothAndEachVariableKeepsItsOwn) {
    using hyperion::parseStaticBuildInputsPolicy;
    const hyperion::StaticBuildInputsPolicy defaults = parseStaticBuildInputsPolicy(std::nullopt, std::nullopt);
    EXPECT_FALSE(defaults.keepHostData) << "HYPERION_STATIC_HOST_MESH_DATA releases by default";
    EXPECT_FALSE(defaults.keepMeshLocalBuffers) << "HYPERION_STATIC_MESH_LOCAL_BUFFERS releases by default";
    EXPECT_TRUE(parseStaticBuildInputsPolicy(text("keep"), std::nullopt).keepHostData);
    EXPECT_FALSE(parseStaticBuildInputsPolicy(text("keep"), std::nullopt).keepMeshLocalBuffers);
    EXPECT_FALSE(parseStaticBuildInputsPolicy(std::nullopt, text("0")).keepHostData);
    EXPECT_TRUE(parseStaticBuildInputsPolicy(std::nullopt, text("0")).keepMeshLocalBuffers);
    EXPECT_TRUE(parseStaticBuildInputsPolicy(text("0"), text("keep")).keepHostData);
    EXPECT_TRUE(parseStaticBuildInputsPolicy(text("0"), text("keep")).keepMeshLocalBuffers);
    // A value that is not 0 or keep releases (the default).
    EXPECT_FALSE(parseStaticBuildInputsPolicy(text("1"), text("release")).keepHostData);
    EXPECT_FALSE(parseStaticBuildInputsPolicy(text("1"), text("release")).keepMeshLocalBuffers);
}

TEST(StaticBuildInputsPolicy, AProcessWithoutTheVariablesReleases) {
    // Both variables are unset in a test environment.
    const hyperion::StaticBuildInputsPolicy& policy = hyperion::staticBuildInputsPolicy();
    EXPECT_FALSE(policy.keepHostData);
    EXPECT_FALSE(policy.keepMeshLocalBuffers);
}
