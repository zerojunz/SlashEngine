#include "sprites.hpp"

#include "slash/asset/assets.hpp"
#include "slash/canvas/sprite_frames.hpp"
#include "slash/canvas/sprite_sheet.hpp"
#include "slash/command/command.hpp"
#include "slash/platform/file.hpp"
#include "slash/render/image.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace slash::library {
namespace {

using command::Reply;
using command::Session;

constexpr int kMaxFrames = 64;

json::Value property(std::string_view type, std::string_view description) {
    json::Value schema;
    schema["type"] = type;
    schema["description"] = description;
    return schema;
}

json::Value integer(std::string_view description, std::int64_t minimum, std::int64_t maximum) {
    json::Value schema = property("integer", description);
    schema["minimum"] = minimum;
    schema["maximum"] = maximum;
    return schema;
}

json::Value object_schema(json::Object properties, json::Array required = {}) {
    json::Value schema;
    schema["type"] = "object";
    schema["additionalProperties"] = false;
    schema["properties"] = std::move(properties);
    if (!required.empty()) {
        schema["required"] = std::move(required);
    }
    return schema;
}

Reply invalid_at(std::string_view path, const std::string& message) {
    return Reply::failure(command::code::kInvalidParams, std::string(path) + ": " + message,
                          json::Value(json::Object{{"path", path}}));
}

Reply failure_at(const Error& error, std::string_view path) {
    json::Value data;
    data["path"] = path;
    return Reply::failure(Reply::failure(error).code, std::string(path) + ": " + error.message,
                          std::move(data));
}

std::string text(const json::Value& params, std::string_view key) {
    const json::Value* member = params.find(key);
    return member != nullptr ? member->as_string() : std::string();
}

int number(const json::Value& params, std::string_view key, int fallback) {
    const json::Value* member = params.find(key);
    return member != nullptr ? static_cast<int>(member->as_int()) : fallback;
}

// A frame of an image: the whole of it, or cell frame of a sheet of hframes by vframes.
Result<render::Image> cut(const render::Image& image, int hframes, int vframes, int frame) {
    if (hframes <= 1 && vframes <= 1) {
        return image;
    }
    auto cells = canvas::slice_sheet(image, std::max(hframes, 1), std::max(vframes, 1), false);
    if (!cells) {
        return cells.error();
    }
    if (frame < 0 || frame >= static_cast<int>(cells.value().size())) {
        return make_error(ErrorCode::InvalidArgument,
                          "frame " + std::to_string(frame) + " is past the sheet's " +
                              std::to_string(cells.value().size()) + " cells");
    }
    return std::move(cells.value()[static_cast<std::size_t>(frame)]);
}

Result<render::Image> load_image(Session& session, const std::string& path) {
    auto image = session.assets().load<render::Image>(path);
    if (!image) {
        return make_error(image.error().code, path + ": " + image.error().message);
    }
    return *image.value();
}

// An animation's frames as images, one per frame.
Result<std::vector<render::Image>> frames_of(Session& session, const canvas::Animation& animation) {
    std::vector<render::Image> out;
    for (const canvas::SpriteFrame& frame : animation.frames) {
        auto image = load_image(session, frame.texture);
        if (!image) {
            return image.error();
        }
        auto cell = cut(image.value(), frame.hframes, frame.vframes, frame.frame);
        if (!cell) {
            return make_error(cell.error().code, frame.texture + ": " + cell.error().message);
        }
        out.push_back(std::move(cell).value());
    }
    return out;
}

// The frames of the "frames" param: each a texture path.
Result<std::vector<render::Image>> listed_frames(Session& session, const json::Array& paths,
                                                 std::string& at) {
    std::vector<render::Image> out;
    for (std::size_t i = 0; i < paths.size(); ++i) {
        auto image = load_image(session, paths[i].as_string());
        if (!image) {
            at = "/frames/" + std::to_string(i);
            return image.error();
        }
        out.push_back(std::move(image).value());
    }
    return out;
}

Result<std::vector<render::Image>> sliced_frames(Session& session, const json::Value& sheet,
                                                 std::string& at) {
    at = "/sheet/path";
    auto image = load_image(session, text(sheet, "path"));
    if (!image) {
        return image.error();
    }
    int columns = number(sheet, "columns", 0);
    int rows = number(sheet, "rows", 0);
    const int cell_width = number(sheet, "cell_width", 0);
    const int cell_height = number(sheet, "cell_height", 0);
    at = "/sheet";
    if ((columns > 0) == (cell_width > 0) || (rows > 0) == (cell_height > 0)) {
        return make_error(ErrorCode::InvalidArgument,
                          "give columns and rows, or cell_width and cell_height");
    }
    const auto width = static_cast<int>(image.value().width);
    const auto height = static_cast<int>(image.value().height);
    if (cell_width > 0) {
        if (width % cell_width != 0 || height % cell_height != 0) {
            return make_error(ErrorCode::InvalidArgument,
                              "the sheet is " + std::to_string(width) + "x" +
                                  std::to_string(height) + ", which " + std::to_string(cell_width) +
                                  "x" + std::to_string(cell_height) + " cells don't divide evenly");
        }
        columns = width / cell_width;
        rows = height / cell_height;
    }
    const json::Value* skip = sheet.find("skip_empty");
    auto frames =
        canvas::slice_sheet(image.value(), columns, rows, skip == nullptr || skip->as_bool());
    if (!frames) {
        return frames.error();
    }
    if (const int count = number(sheet, "count", 0);
        count > 0 && count < static_cast<int>(frames.value().size())) {
        frames.value().resize(static_cast<std::size_t>(count));
    }
    return frames;
}

struct Generated {
    std::vector<render::Image> frames;
    json::Array ids;
    std::vector<canvas::Rgba> palette;
    std::optional<canvas::Rgba> outline;
};

// Each frame refined by the generator from the one before it (the first from the reference),
// then held to the reference's palette and outline.
Result<Generated> generated_frames(Session& session, const json::Value& generate, std::string& at) {
    std::vector<std::string> prompts;
    if (const json::Value* listed = generate.find("prompts"); listed != nullptr) {
        for (const json::Value& prompt : listed->as_array()) {
            prompts.push_back(prompt.as_string());
        }
    } else if (generate.find("prompt") != nullptr) {
        const int count = number(generate, "count", 4);
        for (int i = 0; i < count; ++i) {
            prompts.push_back(text(generate, "prompt") + " (frame " + std::to_string(i + 1) +
                              " of " + std::to_string(count) + ")");
        }
    }
    at = "/generate";
    if (prompts.empty()) {
        return make_error(ErrorCode::InvalidArgument, "give prompts, or a prompt and a count");
    }
    const std::string reference = text(generate, "reference");
    at = "/generate/reference";
    auto bytes = asset_bytes(session, reference);
    if (!bytes) {
        return bytes.error();
    }
    auto decoded = render::decode_image(bytes.value());
    if (!decoded) {
        return make_error(decoded.error().code,
                          "the reference isn't an image: " + decoded.error().message);
    }
    Generated out;
    out.palette = canvas::palette_of(decoded.value(), number(generate, "colors", 32));
    const json::Value* outline = generate.find("outline");
    if (outline == nullptr || outline->as_bool()) {
        out.outline = canvas::outline_of(decoded.value());
    }
    std::string parent = reference;
    for (std::size_t i = 0; i < prompts.size(); ++i) {
        json::Value asked;
        asked["id"] = parent;
        asked["prompt"] = prompts[i];
        if (const json::Value* generator = generate.find("generator"); generator != nullptr) {
            asked["generator"] = *generator;
        }
        at = generate.find("prompts") != nullptr ? "/generate/prompts/" + std::to_string(i)
                                                 : "/generate/prompt";
        Reply made = session.call("asset.refine", asked);
        if (!made.ok) {
            return make_error(ErrorCode::InvalidArgument,
                              "frame " + std::to_string(i) + ": " + made.message);
        }
        parent = made.value["id"].as_string();
        auto frame_bytes = asset_bytes(session, parent);
        if (!frame_bytes) {
            return frame_bytes.error();
        }
        auto frame = render::decode_image(frame_bytes.value());
        if (!frame) {
            return make_error(frame.error().code, "frame " + std::to_string(i) +
                                                      " isn't an image: " + frame.error().message);
        }
        canvas::quantize(frame.value(), out.palette);
        if (out.outline) {
            canvas::draw_outline(frame.value(), *out.outline);
        }
        out.frames.push_back(std::move(frame).value());
        out.ids.emplace_back(parent);
    }
    return out;
}

std::string frames_file_for(const std::string& path) {
    const std::size_t dot = path.rfind('.');
    const std::size_t slash = path.rfind('/');
    const bool has_suffix = dot != std::string::npos && (slash == std::string::npos || dot > slash);
    return (has_suffix ? path.substr(0, dot) : path) + std::string(canvas::kSpriteFramesSuffix);
}

Reply sprite_sheet(Session& session, const json::Value& params) {
    const std::string path = text(params, "path");
    if (!path.ends_with(".png")) {
        return invalid_at("/path", "the atlas is a .png file; got \"" + path + "\"");
    }
    std::string frames_file = text(params, "frames_file");
    if (frames_file.empty()) {
        frames_file = frames_file_for(path);
    } else if (!frames_file.ends_with(canvas::kSpriteFramesSuffix)) {
        return invalid_at("/frames_file", "expected a " + std::string(canvas::kSpriteFramesSuffix) +
                                              " file; got \"" + frames_file + "\"");
    }
    const json::Value* frames_param = params.find("frames");
    const json::Value* sheet_param = params.find("sheet");
    const json::Value* generate_param = params.find("generate");
    const int sources = static_cast<int>(frames_param != nullptr) +
                        static_cast<int>(sheet_param != nullptr) +
                        static_cast<int>(generate_param != nullptr);
    if (sources != 1) {
        return invalid_at("", "give one of frames, sheet and generate");
    }
    auto atlas_file = session.resolve_path(path);
    if (!atlas_file) {
        return failure_at(atlas_file.error(), "/path");
    }
    auto frames_full = session.resolve_path(frames_file);
    if (!frames_full) {
        return failure_at(frames_full.error(), "/frames_file");
    }
    // What the frames file holds now, which keeps its other animations.
    json::Value doc;
    if (platform::exists(frames_full.value())) {
        auto existing = platform::read_file(frames_full.value());
        if (!existing) {
            return failure_at(existing.error(), "/frames_file");
        }
        auto parsed = json::parse(existing.value());
        if (!parsed) {
            return failure_at(parsed.error(), "/frames_file");
        }
        if (auto checked = canvas::parse_sprite_frames(parsed.value()); !checked) {
            return failure_at(checked.error(), "/frames_file");
        }
        doc = std::move(parsed).value();
    } else {
        doc["animations"] = json::Object{};
        doc["format"] = 1;
    }

    std::string at;
    Result<std::vector<render::Image>> frames = std::vector<render::Image>{};
    Generated generated;
    if (frames_param != nullptr) {
        frames = listed_frames(session, frames_param->as_array(), at);
    } else if (sheet_param != nullptr) {
        frames = sliced_frames(session, *sheet_param, at);
    } else {
        auto made = generated_frames(session, *generate_param, at);
        if (!made) {
            return failure_at(made.error(), at);
        }
        generated = std::move(made).value();
        frames = std::move(generated.frames);
    }
    if (!frames) {
        return failure_at(frames.error(), at);
    }
    if (frames.value().size() > static_cast<std::size_t>(kMaxFrames)) {
        return invalid_at(at, "an animation takes at most " + std::to_string(kMaxFrames) +
                                  " frames; got " + std::to_string(frames.value().size()));
    }
    auto packed = canvas::pack_frames(frames.value(), number(params, "columns", 0));
    if (!packed) {
        return failure_at(packed.error(), "/columns");
    }
    auto png = render::encode_png(packed.value().atlas);
    if (!png) {
        return Reply::failure(png.error());
    }

    const int count = static_cast<int>(frames.value().size());
    const std::string animation = text(params, "animation");
    json::Value entry;
    entry["texture"] = path;
    entry["hframes"] = packed.value().columns;
    entry["vframes"] = packed.value().rows;
    if (count != packed.value().columns * packed.value().rows) {
        json::Array indices;
        for (int i = 0; i < count; ++i) {
            indices.emplace_back(i);
        }
        entry["frames"] = std::move(indices);
    }
    const double fps = params.find("fps") != nullptr ? params.find("fps")->as_double() : 8.0;
    if (fps == std::floor(fps) && fps < 1000.0) {
        entry["fps"] = static_cast<std::int64_t>(fps);
    } else {
        entry["fps"] = fps;
    }
    const json::Value* loop = params.find("loop");
    const bool loops = loop == nullptr || loop->as_bool();
    if (!loops) {
        entry["loop"] = false;
    }
    doc["animations"][animation] = std::move(entry);
    if (auto checked = canvas::parse_sprite_frames(doc); !checked) {
        return Reply::failure(checked.error());
    }
    if (auto written = session.write_file(atlas_file.value(), png.value()); !written) {
        return failure_at(written.error(), "/path");
    }
    if (auto written = session.write_file(frames_full.value(), json::write(doc) + "\n"); !written) {
        return failure_at(written.error(), "/frames_file");
    }

    json::Value out;
    out["path"] = path;
    out["frames_file"] = frames_file;
    out["animation"] = animation;
    out["frames"] = count;
    out["columns"] = packed.value().columns;
    out["rows"] = packed.value().rows;
    out["cell"] = json::Array{packed.value().cell_width, packed.value().cell_height};
    if (generate_param != nullptr) {
        out["generated"] = std::move(generated.ids);
        out["palette"] = static_cast<std::int64_t>(generated.palette.size());
        if (generated.outline) {
            out["outline"] = canvas::hex_color(*generated.outline);
        }
    }
    json::Value check =
        canvas::to_json(canvas::check_frames(frames.value(), loops, generated.palette));
    check.as_object().erase("frames");
    check.as_object().erase("cell");
    out["check"] = std::move(check);
    return Reply::success(std::move(out));
}

Reply sprite_check(Session& session, const json::Value& params) {
    const std::string path = text(params, "path");
    auto animations = session.assets().load<canvas::SpriteFrames>(path);
    if (!animations) {
        return failure_at(animations.error(), "/path");
    }
    // The reference's palette, which drift is measured from instead of each first frame's.
    std::vector<canvas::Rgba> palette;
    if (const std::string reference = text(params, "reference"); !reference.empty()) {
        auto bytes = asset_bytes(session, reference);
        if (!bytes) {
            return failure_at(bytes.error(), "/reference");
        }
        auto decoded = render::decode_image(bytes.value());
        if (!decoded) {
            return failure_at(decoded.error(), "/reference");
        }
        palette = canvas::palette_of(decoded.value(), number(params, "colors", 32));
    }
    const std::string only = text(params, "animation");
    json::Value out;
    out["path"] = path;
    json::Value checked = json::Object{};
    for (const auto& [name, animation] : animations.value()->animations) {
        if (!only.empty() && name != only) {
            continue;
        }
        auto frames = frames_of(session, animation);
        if (!frames) {
            return failure_at(frames.error(), "/path");
        }
        checked[name] =
            canvas::to_json(canvas::check_frames(frames.value(), animation.loop, palette));
    }
    if (!only.empty() && checked.as_object().empty()) {
        json::Array names;
        for (const auto& [name, animation] : animations.value()->animations) {
            names.emplace_back(name);
        }
        return invalid_at("/animation",
                          "no animation \"" + only + "\"; there are " +
                              json::write(json::Value(std::move(names)), json::Style::Compact));
    }
    out["animations"] = std::move(checked);
    return Reply::success(std::move(out));
}

} // namespace

void register_sprite_commands(command::Registry& registry) {
    json::Value frames = property("array", "Each frame's image, as a texture path.");
    frames["items"] = property("string", "A texture path.");
    frames["minItems"] = 1;
    frames["maxItems"] = kMaxFrames;

    json::Value sheet = object_schema(
        {{"path", property("string", "The sheet, as a texture path.")},
         {"columns", integer("Cells across; or cell_width.", 1, 256)},
         {"rows", integer("Cells down; or cell_height.", 1, 256)},
         {"cell_width", integer("A cell's width in pixels; or columns.", 1, 8192)},
         {"cell_height", integer("A cell's height in pixels; or rows.", 1, 8192)},
         {"count", integer("Frames to keep, from the first.", 1, kMaxFrames)},
         {"skip_empty", property("boolean", "Leave out cells with no opaque pixel; default "
                                            "true.")}},
        {"path"});
    sheet["description"] = "Slice a sheet: by columns and rows, or by cell size, left to right "
                           "then down.";

    json::Value prompts = property("array", "What each frame shows, one per frame: the pose or "
                                            "the step of the motion.");
    prompts["items"] = property("string", "A frame's prompt.");
    prompts["minItems"] = 1;
    prompts["maxItems"] = kMaxFrames;
    json::Value generate = object_schema(
        {{"reference",
          property("string", "The library image of the character (its ID or the start of it), "
                             "whose palette and outline every frame keeps.")},
         {"prompts", std::move(prompts)},
         {"prompt", property("string", "The motion, for count frames; or prompts.")},
         {"count", integer("Frames, with prompt; default 4.", 1, kMaxFrames)},
         {"generator", property("string", "The generator in providers.json; default the "
                                          "default image generator.")},
         {"colors",
          integer("Most colors kept from the reference, most used first; default 32.", 2, 256)},
         {"outline", property("boolean", "Redraw each frame's edge in the reference's outline "
                                         "color, when it has one; default true.")}},
        {"reference"});
    generate["description"] =
        "Generate the frames with the asset library: each one asset.refine of the frame "
        "before it (the first of the reference), held to the reference's palette and outline.";

    json::Value fps = property("number", "Frames per second; default 8.");
    fps["exclusiveMinimum"] = 0;
    registry.add({
        .name = "sprite.sheet",
        .description =
            "Makes one animation's sprite sheet: its frames generated with the asset library "
            "(generate: each refined from the last and held to a reference's palette and "
            "outline), sliced from a sheet (sheet) or listed (frames), packed into an atlas "
            ".png of equal cells (each frame centered and on the cell's bottom) and added to a "
            ".frames.json, keeping its other animations. Returns the atlas's layout, the "
            "generated assets' IDs, and sprite.check's measure of the frames.",
        .capabilities = {command::Capability::Read, command::Capability::Filesystem},
        .effect = command::Effect::Read,
        .params = object_schema(
            {{"path", property("string", "The atlas to write, a .png project path.")},
             {"animation", property("string", "The animation's name in the .frames.json.")},
             {"frames_file", property("string", "The .frames.json to add it to; default path's "
                                                "name with .frames.json.")},
             {"fps", std::move(fps)},
             {"loop", property("boolean", "Whether it loops; default true.")},
             {"columns", integer("Atlas columns; default as square as it can be.", 1, 256)},
             {"frames", std::move(frames)},
             {"sheet", std::move(sheet)},
             {"generate", std::move(generate)}},
            {"path", "animation"}),
        .handler = sprite_sheet,
    });

    registry.add({
        .name = "sprite.check",
        .description =
            "Measures how consistent an animation's frames are, each against the one before "
            "it (and the first against the last when it loops): silhouette overlap, how far the "
            "shape's center jumps, how much its size changes and how many pixels take colors the "
            "first frame (or a reference) lacks, with an issue for each frame past a limit (empty, "
            "overlap under "
            "50%, a jump over 15% of the cell, a size change over 25%, drift over 10%).",
        .capabilities = {command::Capability::Read},
        .effect = command::Effect::Read,
        .params = object_schema(
            {{"path", property("string", "The animations: a .frames.json or an Aseprite file.")},
             {"animation", property("string", "Only this one; default every animation.")},
             {"reference", property("string", "A library image (its ID or the start of it) "
                                              "whose palette drift is measured from; default "
                                              "each animation's first frame.")},
             {"colors", integer("With reference: most of its colors kept, most used first; "
                                "default 32.",
                                2, 256)}},
            {"path"}),
        .handler = sprite_check,
    });
}

} // namespace slash::library
