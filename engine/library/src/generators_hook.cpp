#include "commands_internal.hpp"

#include "slash/core/json.hpp"
#include "slash/library/library.hpp"
#include "slash/render/image.hpp"
#include "slash/scene3d/material.hpp"
#include "slash/scene3d/recipe.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::library::detail {
namespace {

constexpr std::uint64_t kSeedMask = 0x7FFFFFFFFFFFFFFFULL;

Error error_from_reply(const command::Reply& reply) {
    ErrorCode code = ErrorCode::PlatformFailure;
    switch (reply.code) {
    case command::code::kNotFound:
        code = ErrorCode::NotFound;
        break;
    case command::code::kPermissionDenied:
        code = ErrorCode::PermissionDenied;
        break;
    case command::code::kInvalidArgument:
    case command::code::kInvalidParams:
        code = ErrorCode::InvalidArgument;
        break;
    case command::code::kPlatformFailure:
    default:
        code = ErrorCode::PlatformFailure;
        break;
    }
    return make_error(code, reply.message);
}

std::string lowercase(std::string_view text) {
    std::string out(text);
    for (char& c : out) {
        c = static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    }
    return out;
}

std::string extension_of(std::string_view path) {
    const std::size_t slash = path.find_last_of('/');
    const std::size_t dot = path.rfind('.');
    if (dot == std::string_view::npos || (slash != std::string_view::npos && dot < slash)) {
        return {};
    }
    const std::string lower = lowercase(path);
    if (lower.ends_with(scene3d::kModelRecipeSuffix)) {
        return std::string(scene3d::kModelRecipeSuffix);
    }
    if (lower.ends_with(scene3d::kStandardMaterialSuffix)) {
        return std::string(scene3d::kStandardMaterialSuffix);
    }
    return lowercase(path.substr(dot));
}

std::int64_t masked_seed(std::uint64_t seed) noexcept {
    return static_cast<std::int64_t>(seed & kSeedMask);
}

Result<command::GeneratedImage> load_image_asset(command::Session& session, Libraries& libs,
                                                 const json::Value& value) {
    const json::Value* id = value.find("id");
    if (id == nullptr || !id->is_string()) {
        return make_error(ErrorCode::PlatformFailure, "generator did not return an asset id");
    }
    auto record = find_asset(session, libs, id->as_string());
    if (!record) {
        return record.error();
    }
    auto bytes = read_asset(libs, record.value());
    if (!bytes) {
        return bytes.error();
    }
    auto image = render::decode_image(bytes.value());
    if (!image) {
        return image.error();
    }
    return command::GeneratedImage{.image = std::move(image).value(),
                                   .asset_id = std::move(record.value().id)};
}

Result<std::string> add_image(command::Session& session, const render::Image& image,
                              std::string_view description) {
    auto libs = open_libraries(session);
    if (!libs) {
        return libs.error();
    }
    if (auto writes = check_writes(session); !writes) {
        return writes.error();
    }
    auto png = render::encode_png(image);
    if (!png) {
        return png.error();
    }
    Record record;
    if (auto described = describe_file(png.value(), "image.png", record); !described) {
        return described.error();
    }
    record.description = trimmed(std::string(description));
    auto stored = libs.value().local().put(png.value(), std::move(record));
    if (!stored) {
        return stored.error();
    }
    share(libs.value(), stored.value(), png.value(), {});
    return std::move(stored.value().id);
}

Result<command::GeneratedImage> refine_image(command::Session& session, const render::Image& base,
                                             const std::string& parent_id,
                                             const command::ImageAsk& ask) {
    auto libs = open_libraries(session);
    if (!libs) {
        return libs.error();
    }
    if (auto writes = check_writes(session); !writes) {
        return writes.error();
    }
    if (parent_id.empty()) {
        return make_error(ErrorCode::InvalidArgument, "parent_id is required to refine an image");
    }
    auto parent = find_asset(session, libs.value(), parent_id);
    if (!parent) {
        return parent.error();
    }
    if (parent.value().type != "image") {
        return make_error(ErrorCode::InvalidArgument, "cannot refine a non-image asset");
    }
    auto png = render::encode_png(base);
    if (!png) {
        return png.error();
    }
    Asked asked;
    asked.request.type = "image";
    asked.request.prompt = ask.prompt;
    asked.request.parent = &parent.value();
    asked.request.parent_data = std::move(png).value();
    asked.keyed["type"] = "image";
    asked.keyed["prompt"] = ask.prompt;
    asked.keyed["parent"] = parent.value().id;
    if (ask.width > 0) {
        asked.request.width = ask.width;
        asked.keyed["width"] = ask.width;
    }
    if (ask.height > 0) {
        asked.request.height = ask.height;
        asked.keyed["height"] = ask.height;
    }
    const std::int64_t seed = masked_seed(ask.seed);
    asked.request.seed = seed;
    asked.keyed["seed"] = seed;
    asked.description = parent.value().description.empty()
                            ? ask.prompt
                            : parent.value().description + "; " + ask.prompt;
    asked.tags = parent.value().tags;

    json::Value params = json::Object{};
    if (!ask.generator.empty()) {
        params["generator"] = ask.generator;
    }
    params["similar"] = false;
    const command::Reply reply = run_generator(session, params, std::move(asked), &parent.value());
    if (!reply.ok) {
        return error_from_reply(reply);
    }
    return load_image_asset(session, libs.value(), reply.value);
}

Result<command::GeneratedImage> draw_image(command::Session& session,
                                           const command::ImageAsk& ask) {
    auto libs = open_libraries(session);
    if (!libs) {
        return libs.error();
    }
    if (auto writes = check_writes(session); !writes) {
        return writes.error();
    }
    Asked asked;
    asked.request.type = "image";
    asked.request.prompt = ask.prompt;
    asked.description = ask.prompt;
    asked.keyed["type"] = "image";
    asked.keyed["prompt"] = ask.prompt;
    if (ask.width > 0) {
        asked.request.width = ask.width;
        asked.keyed["width"] = ask.width;
    }
    if (ask.height > 0) {
        asked.request.height = ask.height;
        asked.keyed["height"] = ask.height;
    }
    const std::int64_t seed = masked_seed(ask.seed);
    asked.request.seed = seed;
    asked.keyed["seed"] = seed;

    json::Value params = json::Object{};
    if (!ask.generator.empty()) {
        params["generator"] = ask.generator;
    }
    params["similar"] = false;
    const command::Reply reply = run_generator(session, params, std::move(asked), nullptr);
    if (!reply.ok) {
        return error_from_reply(reply);
    }
    return load_image_asset(session, libs.value(), reply.value);
}

Result<command::GeneratedModel> make_model(command::Session& session, const std::string& concept_id,
                                           const command::ModelAsk& ask) {
    auto libs = open_libraries(session);
    if (!libs) {
        return libs.error();
    }
    if (auto writes = check_writes(session); !writes) {
        return writes.error();
    }
    Asked asked;
    asked.request.type = "model";
    asked.request.prompt = ask.prompt;
    asked.description = ask.prompt;
    asked.keyed["type"] = "model";

    json::Value params = json::Object{};
    params["type"] = "model";
    params["prompt"] = ask.prompt;
    params["image"] = concept_id;
    params["similar"] = false;
    if (!ask.generator.empty()) {
        params["generator"] = ask.generator;
    }
    if (ask.review > 0) {
        params["review"] = ask.review;
    }
    const command::Reply reply = generate_model(session, params, std::move(asked));
    if (!reply.ok) {
        return error_from_reply(reply);
    }
    const json::Value* id = reply.value.find("id");
    if (id == nullptr || !id->is_string()) {
        return make_error(ErrorCode::PlatformFailure, "model generator did not return an asset id");
    }
    auto record = find_asset(session, libs.value(), id->as_string());
    if (!record) {
        return record.error();
    }
    auto glb = read_asset(libs.value(), record.value());
    if (!glb) {
        return glb.error();
    }
    command::GeneratedModel out;
    out.glb = std::move(glb).value();
    out.asset_id = std::move(record.value().id);
    if (const json::Value* attempts = reply.value.find("attempts"); attempts != nullptr) {
        out.reviews = *attempts;
    } else if (const json::Value* review = reply.value.find("review"); review != nullptr) {
        out.reviews = json::Array{*review};
    }
    return out;
}

Result<std::string> keep_file(command::Session& session, std::string_view path,
                              std::string_view bytes, std::string_view description,
                              std::span<const std::string> tags) {
    if (type_of(extension_of(path)).empty()) {
        return std::string{};
    }
    auto libs = open_libraries(session);
    if (!libs) {
        return libs.error();
    }
    if (auto writes = check_writes(session); !writes) {
        return writes.error();
    }
    Record given;
    given.description = trimmed(std::string(description));
    given.tags.assign(tags.begin(), tags.end());
    PartWork work;
    work.recipe = &given;
    auto form = library_form(session, libs.value(), std::string(bytes), std::string(path), work);
    if (!form) {
        return form.error();
    }
    Record record;
    if (auto described = describe_file(form.value(), path, record,
                                       parts_reader(session, libs.value(), work.added));
        !described) {
        return described.error();
    }
    record.description = given.description.empty() ? stem_of(path) : given.description;
    record.tags = std::move(given.tags);
    for (const NewPart& part : work.added) {
        if (!part.stored) {
            auto stored_part = libs.value().local().put(part.data, part.record);
            if (!stored_part) {
                return stored_part.error();
            }
            share(libs.value(), stored_part.value(), part.data, {});
        }
    }
    auto stored = libs.value().local().put(form.value(), std::move(record));
    if (!stored) {
        return stored.error();
    }
    share(libs.value(), stored.value(), form.value(), {});
    return std::move(stored.value().id);
}

}

command::Generators make_generators() {
    command::Generators hook;
    hook.refine_image = refine_image;
    hook.draw_image = draw_image;
    hook.add_image = add_image;
    hook.make_model = make_model;
    hook.keep_file = keep_file;
    return hook;
}

}
