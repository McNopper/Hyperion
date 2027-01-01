#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <new>
#include <string>

#include "demo/Application.hpp"
#include "harmonia/app/AppConfig.hpp"
#include "harmonia/app/CliParser.hpp"
#include "harmonia/core/HostMemoryBudget.hpp"
#include "harmonia/core/Logger.hpp"

namespace {
bool consumeValue(int& index, int argc, char* const argv[], std::string_view option, std::uint32_t& outValue) {
    std::string_view arg = argv[index];
    if (arg.starts_with(option) && arg.size() > option.size() && arg[option.size()] == '=') {
        return harmonia::app::CliParser::parseUint32(arg.substr(option.size() + 1), outValue);
    }
    if (arg == option && (index + 1) < argc) {
        ++index;
        return harmonia::app::CliParser::parseUint32(argv[index], outValue);
    }
    return false;
}

bool consumeFloatValue(int& index, int argc, char* const argv[], std::string_view option, float& outValue) {
    std::string_view text;
    const std::string_view arg = argv[index];
    if (arg.starts_with(option) && arg.size() > option.size() && arg[option.size()] == '=') {
        text = arg.substr(option.size() + 1);
    } else if (arg == option && (index + 1) < argc) {
        text = argv[++index];
    } else {
        return false;
    }
    const std::string owned(text);
    char* end = nullptr;
    const float parsed = std::strtof(owned.c_str(), &end);
    if (end != owned.c_str() + owned.size())
        return false;
    outValue = parsed;
    return true;
}
} // namespace

int main(int argc, char* const argv[]) {
    try {
        harmonia::core::Logger::setTag("HYPERION");
        harmonia::app::AppConfig config;
        config.title = "Hyperion — Path Tracer";
        config.width = harmonia::app::AppConfig::kDemoWidth;
        config.height = harmonia::app::AppConfig::kDemoHeight;
        config.assetsDir = HYPERION_ASSETS_DIR;
        config.sceneFile = "cornell_classic.scene.toml";
        hyperion::Application::DemoConfig demoConfig;

        for (int i = 1; i < argc; ++i) {
            std::uint32_t value = 0;
            if (consumeValue(i, argc, argv, "--spp", value)) {
                demoConfig.spp = value;
                demoConfig.sppExplicit = true;
            } else if (consumeValue(i, argc, argv, "--depth", value)) {
                demoConfig.maxDepth = value;
                demoConfig.maxDepthExplicit = true;
            } else if (consumeValue(i, argc, argv, "--photon-count", value)) {
                if (value == 0U) {
                    harmonia::core::Logger::error("--photon-count must be positive");
                    return 2;
                }
                demoConfig.photonCount = value;
            } else if (consumeValue(i, argc, argv, "--photon-camera-batch", value)) {
                if (value == 0U) {
                    harmonia::core::Logger::error("--photon-camera-batch must be positive");
                    return 2;
                }
                demoConfig.photonCameraBatch = value;
            } else if (consumeValue(i, argc, argv, "--photon-camera-scatter-target", value)) {
                demoConfig.photonCameraScatterTarget = value;
            } else if (consumeValue(i, argc, argv, "--photon-capacity", value)) {
                if (value == 0U || (value & (value - 1U)) != 0U) {
                    harmonia::core::Logger::error("--photon-capacity must be a nonzero power of two");
                    return 2;
                }
                demoConfig.photonCapacity = value;
            } else if (float floatValue = 0.0F; consumeFloatValue(i, argc, argv, "--photon-radius-scale", floatValue)) {
                if (!std::isfinite(floatValue) || floatValue <= 0.0F) {
                    harmonia::core::Logger::error("--photon-radius-scale must be finite and positive");
                    return 2;
                }
                demoConfig.photonRadiusScale = floatValue;
            } else if (float floatValue = 0.0F;
                       consumeFloatValue(i, argc, argv, "--photon-radius-exponent", floatValue)) {
                if (!std::isfinite(floatValue) || floatValue <= 0.0F) {
                    harmonia::core::Logger::error("--photon-radius-exponent must be finite and positive");
                    return 2;
                }
                demoConfig.photonRadiusExponent = floatValue;
            } else if (std::string_view arg = argv[i]; arg == "--sms-mode") {
                // GI-SMS #2: off = ordinary-PT reference. Spatial reuse is Theia-only.
                if (i + 1 >= argc) {
                    harmonia::core::Logger::error("--sms-mode requires a value: off or local");
                    return 2;
                }
                const std::string_view mode = argv[++i];
                if (mode == "off") {
                    demoConfig.smsEnabled = false;
                } else if (mode == "local") {
                    demoConfig.smsEnabled = true;
                } else {
                    harmonia::core::Logger::error(
                        "Unknown --sms-mode value: '{}' (expected off or local; reuse is Theia-only)", mode);
                    return 2;
                }
            } else if (std::string_view arg = argv[i]; arg == "--sms-volume") {
                demoConfig.smsVolumeEnabled = true;
            } else if (std::string_view arg = argv[i]; arg == "--photon-mode") {
                if (i + 1 >= argc) {
                    harmonia::core::Logger::error("--photon-mode requires a value: off or volume");
                    return 2;
                }
                const std::string_view mode = argv[++i];
                if (mode == "off") {
                    demoConfig.photonEnabled = false;
                } else if (mode == "volume") {
                    demoConfig.photonEnabled = true;
                } else {
                    harmonia::core::Logger::error("Unknown --photon-mode value: '{}' (expected off or volume)", mode);
                    return 2;
                }
            } else if (harmonia::app::CliParser::applyCommonArg(config, i, argc, argv)) {
                continue;
            } else {
                harmonia::core::Logger::error("Unrecognized command-line argument: {}", argv[i]);
                return 2;
            }
        }

        if (demoConfig.smsVolumeEnabled && (!demoConfig.smsEnabled || demoConfig.photonEnabled)) {
            harmonia::core::Logger::error("--sms-volume requires --sms-mode local and --photon-mode off");
            return 2;
        }

        // The application object lives inside the try: when an allocation fails, its
        // destructor has brought the device to rest before the handler reports.
        hyperion::Application app;
        return app.run(std::move(config), std::move(demoConfig));
    } catch (const std::bad_alloc&) {
        // A host allocation failure is one ERROR line and exit code 2 instead of
        // std::terminate (core/HostMemoryBudget.hpp); the README lists the exit codes.
        return harmonia::core::logHostMemoryExhausted();
    }
}
