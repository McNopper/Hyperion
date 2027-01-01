// Hyperion's composite-site test for distance haze (shaders/raygen.slang:140-155).
//
// Hyperion composites haze once per camera ray after path tracing:
//   if (hazeActive(haze) && primaryT < kInf && !matteHoldout)
//       sampleRadiance = hazeComposite(sampleRadiance, tau, sky);
// The haze never enters the path estimator, so at a fixed seed a sample i has the
// same clear radiance C_i and blurred sky S_i in every run, while u_i = exp(-d * k_i)
// scales with density d. For haze densities d and 2d:
//   r(d)  - C = (1 - u)  * (S - C)
//   r(2d) - C = (1 - u^2)* (S - C) = (1 + u) * (r(d) - C)
// so on an interior surface patch the ratio of summed radiance deltas equals
// 1 + u exactly up to per-sample k_i spread (measured < 3e-5 over 5x5 patches).
// Sky pixels (primaryT == kInf) skip the branch entirely and stay bit-identical.

#include <OpenImageIO/imagebuf.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <limits>
#include <slang-math/slang-math.hpp>
#include <string>
#include <utility>
#include <vector>

#include "demo/Application.hpp"
#include "harmonia/renderer/CameraAssembly.hpp"
#include "harmonia/scene/SceneLoader.hpp"
#include "harmonia/scene_reader/AetherSceneReader.hpp"

namespace {

constexpr std::uint32_t kWidth = 320U;
constexpr std::uint32_t kHeight = 240U;
constexpr std::uint32_t kSpp = 256U;
constexpr std::uint32_t kSeed = 17U;
constexpr double kDensity1 = 0.04;
constexpr double kDensity2 = 0.08;        // exact 2*d1, as the identity requires
constexpr double kRatioTolerance = 0.001; // measured deviations are ~2e-6..2.4e-5

struct Box {
    std::string id;
    sm::float3 min;
    sm::float3 max;
    sm::float3 center;
};

struct HitInfo {
    int boxIndex = -1; // -1 = no geometry hit (sky / primaryT == kInf)
    double distance = std::numeric_limits<double>::infinity();
    bool frontZ = false;
};

float componentAt(const sm::float3& v, int axis) {
    return axis == 0 ? v.x : (axis == 1 ? v.y : v.z);
}

// Entry distance t >= 0 of a ray/box slab intersection; infinity when missed.
double rayBoxDistance(const sm::float3& o, const sm::float3& d, const Box& box, bool* frontZFace) {
    double tEnter = 0.0;
    double tExit = std::numeric_limits<double>::infinity();
    bool enterFromMx = false;
    for (int axis = 0; axis < 3; ++axis) {
        const double origin = componentAt(o, axis);
        const double dir = componentAt(d, axis);
        const double mn = componentAt(box.min, axis);
        const double mx = componentAt(box.max, axis);
        if (std::abs(dir) < 1.0e-15) {
            if (origin < mn || origin > mx) {
                return std::numeric_limits<double>::infinity();
            }
            continue;
        }
        const double ta = (mn - origin) / dir;
        const double tb = (mx - origin) / dir;
        const double nT = std::min(ta, tb);
        const double fT = std::max(ta, tb);
        if (nT > tEnter) {
            tEnter = nT;
            enterFromMx = (tb < ta);
        }
        tExit = std::min(tExit, fT);
    }
    if (tExit < tEnter) {
        return std::numeric_limits<double>::infinity();
    }
    if (frontZFace != nullptr) {
        *frontZFace = enterFromMx && d.z < 0.0F;
    }
    return tEnter;
}

// Exact optical depth at unit density of hazeOpticalDepth (haze.slang:34-50),
// in double precision (-expm1(-x)/x avoids small-x cancellation); caller scales
// by density.
double unitOpticalDepth(const sm::float3& a, const sm::float3& b, double height) {
    const double dx = double(b.x) - a.x;
    const double dy = double(b.y) - a.y;
    const double dz = double(b.z) - a.z;
    const double length = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (length < 1.0e-9) {
        return 0.0;
    }
    const double x = dy / height;
    const double factor = std::abs(x) > 1.0e-2 ? (-std::expm1(-x)) / x : (1.0 - 0.5 * x + x * x / 6.0);
    return length * std::exp(-double(a.y) / height) * factor;
}

// Exact pixel-centre unjittered ray of raygen.slang lines 25-33 (jitter = 0.5).
std::vector<sm::float3> pixelCentreDirections(const harmonia::renderer::Camera& camera) {
    const harmonia::CameraData cd = camera.getCameraData(0U, 16U);
    std::vector<sm::float3> dirs(static_cast<std::size_t>(kWidth) * kHeight);
    for (std::uint32_t y = 0; y < kHeight; ++y) {
        for (std::uint32_t x = 0; x < kWidth; ++x) {
            const float uvx = (static_cast<float>(x) + 0.5F) / static_cast<float>(kWidth);
            const float uvy = 1.0F - (static_cast<float>(y) + 0.5F) / static_cast<float>(kHeight);
            const sm::float4 clipPos(uvx * 2.0F - 1.0F, uvy * 2.0F - 1.0F, 0.0F, 1.0F);
            sm::float4 viewPos = cd.invProj * clipPos;
            const float w = std::max(viewPos.w, 1.0e-6F);
            const sm::float4 vd = cd.invView * sm::float4(viewPos.x / w, viewPos.y / w, viewPos.z / w, 0.0F);
            dirs[static_cast<std::size_t>(y) * kWidth + x] = sm::normalize(sm::float3(vd.x, vd.y, vd.z));
        }
    }
    return dirs;
}

std::vector<Box> sceneBoxes(const aether::SceneDesc& desc) {
    std::vector<Box> boxes;
    for (const auto& node : desc.nodes) {
        if (node.meshName.empty() || !node.parent.empty()) {
            continue;
        }
        const aether::MeshDesc* mesh = nullptr;
        for (const auto& m : desc.meshes) {
            if (m.name == node.meshName) {
                mesh = &m;
                break;
            }
        }
        if (mesh == nullptr || !mesh->bounds.has_value()) {
            continue;
        }
        const aether::Aabb& lb = *mesh->bounds;
        Box box;
        box.id = node.id;
        box.min = sm::float3{
            std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max()};
        box.max = sm::float3{
            -std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(), -std::numeric_limits<float>::max()};
        for (int corner = 0; corner < 8; ++corner) {
            const sm::float3 local{
                (corner & 1) != 0 ? lb.max.x : lb.min.x,
                (corner & 2) != 0 ? lb.max.y : lb.min.y,
                (corner & 4) != 0 ? lb.max.z : lb.min.z,
            };
            const sm::float3 scaled{local.x * node.scale.x, local.y * node.scale.y, local.z * node.scale.z};
            const sm::float3 world = node.translation + (node.rotation * scaled);
            box.min.x = std::min(box.min.x, world.x);
            box.min.y = std::min(box.min.y, world.y);
            box.min.z = std::min(box.min.z, world.z);
            box.max.x = std::max(box.max.x, world.x);
            box.max.y = std::max(box.max.y, world.y);
            box.max.z = std::max(box.max.z, world.z);
        }
        box.center = 0.5F * (box.min + box.max);
        boxes.push_back(box);
    }
    return boxes;
}

int findBoxById(const std::vector<Box>& boxes, const std::string& id) {
    for (std::size_t i = 0; i < boxes.size(); ++i) {
        if (boxes[i].id == id) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

std::vector<HitInfo>
computeHits(const std::vector<sm::float3>& dirs, const sm::float3& origin, const std::vector<Box>& boxes) {
    std::vector<HitInfo> hits(dirs.size());
    for (std::size_t i = 0; i < dirs.size(); ++i) {
        double bestT = std::numeric_limits<double>::infinity();
        int bestBox = -1;
        bool bestFrontZ = false;
        for (std::size_t b = 0; b < boxes.size(); ++b) {
            bool frontZ = false;
            const double t = rayBoxDistance(origin, dirs[i], boxes[b], &frontZ);
            if (t < bestT) {
                bestT = t;
                bestBox = static_cast<int>(b);
                bestFrontZ = frontZ;
            }
        }
        if (bestBox >= 0) {
            hits[i] = HitInfo{bestBox, bestT, bestFrontZ};
        }
    }
    return hits;
}

// Deep-interior sky: no geometry on the centre ray and no geometry on any pixel
// within Chebyshev distance 3, so every jittered sample (jitter < 1 pixel) also
// misses all geometry and gets primaryT == kInf on all samples.
std::vector<int> interiorSkyPixels(const std::vector<HitInfo>& hits) {
    std::vector<int> sky;
    for (int y = 0; y < static_cast<int>(kHeight); ++y) {
        for (int x = 0; x < static_cast<int>(kWidth); ++x) {
            bool allMiss = true;
            for (int dy = -3; dy <= 3 && allMiss; ++dy) {
                for (int dx = -3; dx <= 3; ++dx) {
                    const int nx = x + dx;
                    const int ny = y + dy;
                    const bool inBounds =
                        nx >= 0 && nx < static_cast<int>(kWidth) && ny >= 0 && ny < static_cast<int>(kHeight);
                    const int idx = inBounds ? ny * static_cast<int>(kWidth) + nx : -1;
                    if (idx < 0 || hits[static_cast<std::size_t>(idx)].boxIndex >= 0) {
                        allMiss = false;
                        break;
                    }
                }
            }
            if (allMiss) {
                sky.push_back(y * static_cast<int>(kWidth) + x);
            }
        }
    }
    return sky;
}

std::vector<int> interiorPatch(int boxIdx,
                               const std::vector<HitInfo>& hits,
                               const std::vector<sm::float3>& dirs,
                               const sm::float3& origin,
                               const std::vector<Box>& boxes) {
    int centreIdx = -1;
    float bestAlign = -2.0F;
    const sm::float3 toCentre = sm::normalize(boxes[static_cast<std::size_t>(boxIdx)].center - origin);
    for (std::size_t i = 0; i < hits.size(); ++i) {
        if (hits[i].boxIndex == boxIdx && hits[i].frontZ) {
            const float align = sm::dot(dirs[i], toCentre);
            if (align > bestAlign) {
                bestAlign = align;
                centreIdx = static_cast<int>(i);
            }
        }
    }
    if (centreIdx < 0) {
        return {};
    }
    const int cx = centreIdx % static_cast<int>(kWidth);
    const int cy = centreIdx / static_cast<int>(kWidth);
    std::vector<int> patch;
    for (int dy = -2; dy <= 2; ++dy) {
        for (int dx = -2; dx <= 2; ++dx) {
            const int x = cx + dx;
            const int y = cy + dy;
            if (x < 0 || x >= static_cast<int>(kWidth) || y < 0 || y >= static_cast<int>(kHeight)) {
                continue;
            }
            const int idx = y * static_cast<int>(kWidth) + x;
            if (hits[static_cast<std::size_t>(idx)].boxIndex == boxIdx && hits[static_cast<std::size_t>(idx)].frontZ) {
                patch.push_back(idx);
            }
        }
    }
    return patch;
}

struct CaptureImage {
    std::vector<std::array<float, 3>> pixels;
    std::string log;
    int exitCode = 1;
};

CaptureImage runCapture(const std::filesystem::path& sceneFile,
                        const std::filesystem::path& outputFile,
                        const std::filesystem::path& assetsDir) {
    CaptureImage result;
    harmonia::app::AppConfig cfg;
    cfg.width = kWidth;
    cfg.height = kHeight;
    cfg.assetsDir = assetsDir;
    cfg.sceneFile = sceneFile;
    cfg.outputFile = outputFile;
    cfg.validation = true;
    cfg.noPostfx = true;
    cfg.rngSeed = kSeed;
    hyperion::Application::DemoConfig demo;
    demo.spp = kSpp;
    demo.sppExplicit = true;
    demo.shaderDir = std::filesystem::path(HYPERION_SHADER_DIR);

    testing::internal::CaptureStdout();
    testing::internal::CaptureStderr();
    int rc = 1;
    {
        hyperion::Application app;
        rc = app.run(std::move(cfg), std::move(demo));
    }
    result.log = testing::internal::GetCapturedStdout() + testing::internal::GetCapturedStderr();
    result.exitCode = rc;
    if (rc != 0) {
        return result;
    }

    OIIO::ImageBuf image(outputFile.string());
    if (!image.read() || image.spec().width != static_cast<int>(kWidth) ||
        image.spec().height != static_cast<int>(kHeight)) {
        result.exitCode = 2;
        return result;
    }
    result.pixels.resize(static_cast<std::size_t>(kWidth) * kHeight);
    for (std::uint32_t y = 0; y < kHeight; ++y) {
        for (std::uint32_t x = 0; x < kWidth; ++x) {
            float rgb[3]{};
            image.getpixel(static_cast<int>(x), static_cast<int>(y), rgb, 3);
            result.pixels[static_cast<std::size_t>(y) * kWidth + x] = {rgb[0], rgb[1], rgb[2]};
        }
    }
    return result;
}

std::string withoutHazeSection(const std::string& text) {
    const std::size_t h0 = text.find("\n[haze]\n");
    if (h0 == std::string::npos) {
        return text;
    }
    const std::size_t heightKey = text.find("\nheight", h0);
    const std::size_t lineEnd = heightKey == std::string::npos ? std::string::npos : text.find('\n', heightKey + 1);
    if (lineEnd == std::string::npos) {
        return text;
    }
    std::string out = text;
    out.erase(h0, lineEnd + 1 - h0);
    return out;
}

std::string withHazeDensity(const std::string& text, double density) {
    const std::size_t h0 = text.find("\n[haze]\n");
    if (h0 == std::string::npos) {
        return {};
    }
    const std::size_t d0 = text.find("density = ", h0);
    if (d0 == std::string::npos) {
        return {};
    }
    const std::size_t dEnd = text.find('\n', d0);
    std::string out = text;
    out.replace(d0, dEnd - d0, "density = " + std::to_string(density));
    return out;
}

} // namespace

TEST(CaptureHaze, RaygenCompositeMatchesExactTransmittanceAndLeavesSkyUnchanged) {
    const std::filesystem::path assets(HYPERION_ASSETS_DIR);
    std::string assetText;
    {
        std::ifstream in(assets / "haze.scene.toml", std::ios::binary);
        assetText.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    ASSERT_FALSE(assetText.empty()) << "haze.scene.toml must exist in Aether assets";
    const std::string clearText = withoutHazeSection(assetText);
    const std::string hazedText1 = withHazeDensity(assetText, kDensity1);
    const std::string hazedText2 = withHazeDensity(assetText, kDensity2);
    ASSERT_EQ(clearText.find("\n[haze]\n"), std::string::npos);
    ASSERT_NE(hazedText1.find("density = " + std::to_string(kDensity1)), std::string::npos);
    ASSERT_NE(hazedText2.find("density = " + std::to_string(kDensity2)), std::string::npos);

    const auto suffix = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const std::filesystem::path root = std::filesystem::temp_directory_path() / ("hyperion_haze_capture_" + suffix);
    std::filesystem::create_directories(root);
    struct DirGuard {
        std::filesystem::path path;
        ~DirGuard() {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }
    } guard{root};

    const std::filesystem::path clearScene = root / "c0.scene.toml";
    const std::filesystem::path hazedScene1 = root / "c1.scene.toml";
    const std::filesystem::path hazedScene2 = root / "c2.scene.toml";
    std::ofstream(clearScene, std::ios::binary) << clearText;
    std::ofstream(hazedScene1, std::ios::binary) << hazedText1;
    std::ofstream(hazedScene2, std::ios::binary) << hazedText2;

    // The scene is read through the engine's reader port (seam 1: no renderer includes a format
    // library); the default reader is Aether's. The test has no Vulkan context, so the engine's
    // loader is not an option here.
    const auto desc = harmonia::scene_reader::aetherSceneReader().readScene(hazedScene1);
    ASSERT_TRUE(desc.has_value()) << "the reader must parse the haze scene";
    ASSERT_TRUE(desc->camera.translation.has_value() && desc->camera.rotation.has_value());
    ASSERT_TRUE(desc->hazeDensity.has_value() && desc->hazeHeight.has_value());
    const double heightScale = *desc->hazeHeight;

    harmonia::scene::SceneLoader::SceneConfig camCfg;
    const sm::float3 pos{(*desc->camera.translation).x, (*desc->camera.translation).y, (*desc->camera.translation).z};
    const sm::quaternion q = *desc->camera.rotation;
    camCfg.cameraPos = pos;
    camCfg.cameraAt = pos + (q * sm::float3{0.0F, 0.0F, -1.0F});
    camCfg.cameraUp = q * sm::float3{0.0F, 1.0F, 0.0F};
    camCfg.cameraVfov = desc->camera.vfov;
    camCfg.cameraEv100 = desc->camera.ev100;
    camCfg.cameraExposureCompensationEv = desc->camera.exposureCompensationEv;

    const auto params = harmonia::renderer::CameraAssembly::fromSceneConfig(
        camCfg, static_cast<float>(kWidth) / static_cast<float>(kHeight));
    ASSERT_TRUE(params.has_value());
    const harmonia::renderer::Camera camera(*params);

    const std::vector<Box> boxes = sceneBoxes(*desc);
    ASSERT_FALSE(boxes.empty());
    const std::vector<sm::float3> dirs = pixelCentreDirections(camera);
    const std::vector<HitInfo> hits = computeHits(dirs, pos, boxes);

    const CaptureImage c0 = runCapture(clearScene, root / "c0.exr", assets);
    ASSERT_EQ(c0.exitCode, 0) << c0.log;
    const CaptureImage c1 = runCapture(hazedScene1, root / "c1.exr", assets);
    ASSERT_EQ(c1.exitCode, 0) << c1.log;
    const CaptureImage c2 = runCapture(hazedScene2, root / "c2.exr", assets);
    ASSERT_EQ(c2.exitCode, 0) << c2.log;
    for (const auto* img : {&c0, &c1, &c2}) {
        EXPECT_EQ(img->log.find("VUID-"), std::string::npos);
        EXPECT_EQ(img->log.find("][ERROR"), std::string::npos);
    }

    // 1. Sky pixels (primaryT == kInf on every sample): bit-identical to clear.
    const std::vector<int> sky = interiorSkyPixels(hits);
    ASSERT_GT(sky.size(), 1000U) << "coverage guard: deep interior sky exists";
    for (const int idx : sky) {
        for (int c = 0; c < 3; ++c) {
            EXPECT_EQ(c1.pixels[static_cast<std::size_t>(idx)][c], c0.pixels[static_cast<std::size_t>(idx)][c])
                << "sky pixel changed under haze d1";
            EXPECT_EQ(c2.pixels[static_cast<std::size_t>(idx)][c], c0.pixels[static_cast<std::size_t>(idx)][c])
                << "sky pixel changed under haze d2";
        }
    }

    // 2. Exact two-density ratio identity on interior front-face patches:
    //    sum(C2 - C0) / sum(C1 - C0) == mean(1 + exp(-d1 * k_unit)) (sky S cancels).
    for (const char* redId : {"Red5", "Red20", "Red80", "Red130High"}) {
        SCOPED_TRACE(std::string("cube ") + redId);
        const int redBox = findBoxById(boxes, redId);
        ASSERT_GE(redBox, 0);
        const std::vector<int> patch = interiorPatch(redBox, hits, dirs, pos, boxes);
        ASSERT_GE(patch.size(), 21U) << "interior patch coverage";

        double num = 0.0, den = 0.0, c0Sum = 0.0, expectedRatio = 0.0;
        for (const int idx : patch) {
            for (int c = 0; c < 3; ++c) {
                num += double(c2.pixels[static_cast<std::size_t>(idx)][c]) -
                       double(c0.pixels[static_cast<std::size_t>(idx)][c]);
                den += double(c1.pixels[static_cast<std::size_t>(idx)][c]) -
                       double(c0.pixels[static_cast<std::size_t>(idx)][c]);
                c0Sum += double(c0.pixels[static_cast<std::size_t>(idx)][c]);
            }
            const HitInfo& h = hits[static_cast<std::size_t>(idx)];
            const sm::float3 end = pos + dirs[static_cast<std::size_t>(idx)] * static_cast<float>(h.distance);
            const double kUnit = unitOpticalDepth(pos, end, heightScale);
            expectedRatio += 1.0 + std::exp(-kDensity1 * kUnit);
        }
        expectedRatio /= static_cast<double>(patch.size());
        const double ratio = num / den;
        std::printf("CaptureHaze %-12s patch=%zu ratio=%.6f expected=%.6f |diff|=%.2e\n",
                    redId,
                    patch.size(),
                    ratio,
                    expectedRatio,
                    std::abs(ratio - expectedRatio));

        // Non-vacuity: haze must change the patch's radiance by well over 5%, and
        // the expected ratio must differ from the no-haze limit of 2.
        ASSERT_GT(std::abs(den), 0.05 * std::abs(c0Sum)) << "patch shows strong haze effect";
        EXPECT_GT(expectedRatio, 1.01) << "sampled transmittance u_mean > 0.01";
        EXPECT_LT(expectedRatio, 1.9) << "expected ratio at least 0.1 below the no-haze limit 2 (tolerance is 0.001)";
        EXPECT_NEAR(ratio, expectedRatio, kRatioTolerance)
            << "measured ratio = " << ratio << ", formula 1 + u = " << expectedRatio;
    }
}
