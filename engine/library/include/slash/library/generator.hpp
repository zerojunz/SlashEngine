#pragma once

#include "slash/ai/config.hpp"
#include "slash/ai/provider.hpp"
#include "slash/ai/transport.hpp"
#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/library/library.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace slash::library {

struct GenerateRequest {
    std::string type;
    std::string prompt;
    int width = 0;
    int height = 0;
    double seconds = 0.0;
    double bpm = 0.0;
    int bar_beats = 0;
    std::string key{}; // NOLINT(readability-redundant-member-init): such as "D minor"
    bool loop = false;
    std::optional<std::int64_t> seed{}; // NOLINT(readability-redundant-member-init)
    const Record* parent = nullptr;
    std::string parent_data{}; // NOLINT(readability-redundant-member-init)
    const Record* image = nullptr;
    std::string image_data{}; // NOLINT(readability-redundant-member-init)
    std::string rig{};        // NOLINT(readability-redundant-member-init)
    std::string script{};     // NOLINT(readability-redundant-member-init)
    json::Value parameters{}; // NOLINT(readability-redundant-member-init)
    std::string folder{};     // NOLINT(readability-redundant-member-init)
};

struct Generated {
    std::string data;
    std::string format;
    std::string model;
    std::optional<std::int64_t> seed;
    double bpm = 0.0;
    std::string key{}; // NOLINT(readability-redundant-member-init)
};

struct GeneratorCapabilities {
    bool images = false;
    bool sounds = false;
    bool refines_images = false;
    bool refines_sounds = false;
    bool music = false;
    bool refines_music = false;
    bool models = false;
    bool rigs = false;
    bool scripts = false;
};

[[nodiscard]] bool makes(const GeneratorCapabilities& can, std::string_view type) noexcept;
[[nodiscard]] bool refines(const GeneratorCapabilities& can, std::string_view type) noexcept;

class Generator {
public:
    virtual ~Generator() = default;

    [[nodiscard]] virtual const GeneratorCapabilities& capabilities() const = 0;
    [[nodiscard]] virtual Result<Generated> generate(const GenerateRequest& request,
                                                     const ai::CancelFlag* cancel = nullptr) = 0;
};

[[nodiscard]] std::shared_ptr<Generator> test_generator();

[[nodiscard]] std::shared_ptr<Generator> blender_generator(std::string program = {},
                                                           int timeout_seconds = 600);

struct GeneratorOptions {
    std::shared_ptr<ai::Transport> transport{}; // NOLINT(readability-redundant-member-init)
    std::function<std::string(const std::string& name)>
        environment{}; // NOLINT(readability-redundant-member-init)
};

struct OpenedGenerator {
    std::shared_ptr<Generator> generator;
    std::string name;
    std::string type;
    std::string model;
    std::string license;
};

[[nodiscard]] Result<OpenedGenerator> open_generator(const ai::Config& config,
                                                     std::string_view name, std::string_view type,
                                                     const GeneratorOptions& options = {});

}
