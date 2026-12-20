#include "slash/canvas/sprite_sheet.hpp"

#include "slash/canvas/aseprite.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <map>
#include <utility>

namespace slash::canvas {
namespace {

constexpr std::uint8_t kHalfAlpha = 128;
constexpr int kMaxAtlasSide = 8192;

std::size_t at(const render::Image& image, int x, int y) {
    return (static_cast<std::size_t>(y) * image.width + static_cast<std::size_t>(x)) * 4;
}

int width_of(const render::Image& image) {
    return static_cast<int>(image.width);
}
int height_of(const render::Image& image) {
    return static_cast<int>(image.height);
}

bool solid(const render::Image& image, int x, int y) {
    return image.pixels[at(image, x, y) + 3] >= kHalfAlpha;
}

Rgba color_at(const render::Image& image, int x, int y) {
    const std::size_t i = at(image, x, y);
    return {image.pixels[i], image.pixels[i + 1], image.pixels[i + 2], image.pixels[i + 3]};
}

bool edge(const render::Image& image, int x, int y) {
    if (!solid(image, x, y)) {
        return false;
    }
    const int w = width_of(image);
    const int h = height_of(image);
    constexpr std::array<std::array<int, 2>, 4> kSides{{{-1, 0}, {1, 0}, {0, -1}, {0, 1}}};
    return std::ranges::any_of(kSides, [&](const std::array<int, 2>& side) {
        const int nx = x + side[0];
        const int ny = y + side[1];
        return nx < 0 || ny < 0 || nx >= w || ny >= h || !solid(image, nx, ny);
    });
}

render::Image blank(int width, int height) {
    render::Image image;
    image.width = static_cast<std::uint32_t>(width);
    image.height = static_cast<std::uint32_t>(height);
    image.pixels.assign(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4, 0);
    return image;
}

void blit(const render::Image& from, render::Image& to, int x, int y) {
    for (int row = 0; row < height_of(from); ++row) {
        const auto begin = from.pixels.begin() + static_cast<std::ptrdiff_t>(at(from, 0, row));
        std::copy(begin, begin + static_cast<std::ptrdiff_t>(from.width) * 4,
                  to.pixels.begin() + static_cast<std::ptrdiff_t>(at(to, x, y + row)));
    }
}

render::Image placed(const render::Image& frame, int width, int height) {
    render::Image cell = blank(width, height);
    blit(frame, cell, (width - width_of(frame)) / 2, height - height_of(frame));
    return cell;
}

struct Shape {
    std::vector<bool> mask;
    int count = 0;
    int left = 0;
    int top = 0;
    int right = -1;
    int bottom = -1;
    double center_x = 0.0;
    double center_y = 0.0;
};

Shape shape_of(const render::Image& image) {
    Shape shape;
    const int w = width_of(image);
    const int h = height_of(image);
    shape.mask.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), false);
    shape.left = w;
    shape.top = h;
    std::int64_t sum_x = 0;
    std::int64_t sum_y = 0;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            if (!solid(image, x, y)) {
                continue;
            }
            shape.mask[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) +
                       static_cast<std::size_t>(x)] = true;
            ++shape.count;
            sum_x += x;
            sum_y += y;
            shape.left = std::min(shape.left, x);
            shape.top = std::min(shape.top, y);
            shape.right = std::max(shape.right, x);
            shape.bottom = std::max(shape.bottom, y);
        }
    }
    if (shape.count > 0) {
        shape.center_x = static_cast<double>(sum_x) / shape.count;
        shape.center_y = static_cast<double>(sum_y) / shape.count;
    }
    return shape;
}

std::uint32_t key_of(Rgba color) {
    return (static_cast<std::uint32_t>(color[0]) << 16U) |
           (static_cast<std::uint32_t>(color[1]) << 8U) | color[2];
}

double rounded(double value) {
    return std::round(value * 1000.0) / 1000.0;
}

std::string percent(double share) {
    return std::to_string(static_cast<int>(std::lround(share * 100.0))) + "%";
}

}

Result<std::vector<render::Image>> slice_sheet(const render::Image& sheet, int columns, int rows,
                                               bool skip_empty) {
    if (columns < 1 || rows < 1) {
        return make_error(ErrorCode::InvalidArgument, "a sheet has at least one column and row");
    }
    if (width_of(sheet) % columns != 0 || height_of(sheet) % rows != 0) {
        return make_error(ErrorCode::InvalidArgument,
                          "the sheet is " + std::to_string(sheet.width) + "x" +
                              std::to_string(sheet.height) + ", which " + std::to_string(columns) +
                              " columns and " + std::to_string(rows) + " rows don't divide evenly");
    }
    const int cell_w = width_of(sheet) / columns;
    const int cell_h = height_of(sheet) / rows;
    std::vector<render::Image> frames;
    for (int row = 0; row < rows; ++row) {
        for (int column = 0; column < columns; ++column) {
            render::Image frame = blank(cell_w, cell_h);
            bool any = false;
            for (int y = 0; y < cell_h; ++y) {
                for (int x = 0; x < cell_w; ++x) {
                    const std::size_t from = at(sheet, column * cell_w + x, row * cell_h + y);
                    const std::size_t to = at(frame, x, y);
                    for (std::size_t c = 0; c < 4; ++c) {
                        frame.pixels[to + c] = sheet.pixels[from + c];
                    }
                    any = any || sheet.pixels[from + 3] != 0;
                }
            }
            if (any || !skip_empty) {
                frames.push_back(std::move(frame));
            }
        }
    }
    if (frames.empty()) {
        return make_error(ErrorCode::InvalidArgument, "every cell of the sheet is empty");
    }
    return frames;
}

Result<PackedSheet> pack_frames(const std::vector<render::Image>& frames, int columns) {
    if (frames.empty()) {
        return make_error(ErrorCode::InvalidArgument, "no frames to pack");
    }
    PackedSheet out;
    for (const render::Image& frame : frames) {
        out.cell_width = std::max(out.cell_width, width_of(frame));
        out.cell_height = std::max(out.cell_height, height_of(frame));
    }
    const int count = static_cast<int>(frames.size());
    out.columns = columns > 0 ? std::min(columns, count) : sheet_columns(count);
    out.rows = (count + out.columns - 1) / out.columns;
    if (out.cell_width < 1 || out.cell_height < 1) {
        return make_error(ErrorCode::InvalidArgument, "the frames are empty images");
    }
    if (out.cell_width * out.columns > kMaxAtlasSide ||
        out.cell_height * out.rows > kMaxAtlasSide) {
        return make_error(ErrorCode::InvalidArgument,
                          "the atlas would be over " + std::to_string(kMaxAtlasSide) +
                              " pixels on a side; use fewer or smaller frames");
    }
    out.atlas = blank(out.cell_width * out.columns, out.cell_height * out.rows);
    for (int i = 0; i < count; ++i) {
        const render::Image& frame = frames[static_cast<std::size_t>(i)];
        blit(frame, out.atlas,
             (i % out.columns) * out.cell_width + (out.cell_width - width_of(frame)) / 2,
             (i / out.columns) * out.cell_height + out.cell_height - height_of(frame));
    }
    return out;
}

template <typename Keep>
std::map<std::uint32_t, std::pair<int, Rgba>> count_colors(const render::Image& image,
                                                           Keep&& keep) {
    std::map<std::uint32_t, std::pair<int, Rgba>> seen;
    for (int y = 0; y < height_of(image); ++y) {
        for (int x = 0; x < width_of(image); ++x) {
            if (keep(image, x, y)) {
                Rgba color = color_at(image, x, y);
                color[3] = 255;
                auto& entry = seen[key_of(color)];
                ++entry.first;
                entry.second = color;
            }
        }
    }
    return seen;
}

std::vector<Rgba> palette_of(const render::Image& image, int count) {
    const auto seen = count_colors(image, solid);
    std::vector<std::pair<int, Rgba>> sorted;
    sorted.reserve(seen.size());
    for (const auto& [key, entry] : seen) {
        sorted.push_back(entry);
    }
    std::ranges::stable_sort(sorted,
                             [](const auto& a, const auto& b) { return a.first > b.first; });
    std::vector<Rgba> out;
    for (const auto& entry : sorted) {
        if (static_cast<int>(out.size()) >= count) {
            break;
        }
        out.push_back(entry.second);
    }
    return out;
}

void quantize(render::Image& image, const std::vector<Rgba>& palette) {
    if (palette.empty()) {
        return;
    }
    for (std::size_t i = 0; i + 3 < image.pixels.size(); i += 4) {
        std::uint8_t* pixel = &image.pixels[i];
        if (pixel[3] < kHalfAlpha) {
            std::fill_n(pixel, 4, std::uint8_t{0});
            continue;
        }
        const Rgba* best = palette.data();
        int best_distance = -1;
        for (const Rgba& color : palette) {
            int distance = 0;
            for (std::size_t c = 0; c < 3; ++c) {
                const int d = static_cast<int>(pixel[c]) - static_cast<int>(color[c]);
                distance += d * d;
            }
            if (best_distance < 0 || distance < best_distance) {
                best_distance = distance;
                best = &color;
            }
        }
        std::copy_n(best->begin(), 3, pixel);
        pixel[3] = 255;
    }
}

std::optional<Rgba> outline_of(const render::Image& image) {
    const auto seen = count_colors(image, edge);
    int edges = 0;
    for (const auto& [key, entry] : seen) {
        edges += entry.first;
    }
    const auto most = std::ranges::max_element(
        seen, [](const auto& a, const auto& b) { return a.second.first < b.second.first; });
    if (most == seen.end() || most->second.first * 10 < edges * 6) {
        return std::nullopt;
    }
    return most->second.second;
}

void draw_outline(render::Image& image, Rgba color) {
    std::vector<std::size_t> edges;
    for (int y = 0; y < height_of(image); ++y) {
        for (int x = 0; x < width_of(image); ++x) {
            if (edge(image, x, y)) {
                edges.push_back(at(image, x, y));
            }
        }
    }
    for (const std::size_t i : edges) {
        std::copy_n(color.begin(), 3, &image.pixels[i]);
    }
}

float silhouette_overlap(const render::Image& a, const render::Image& b) {
    const int width = std::max(width_of(a), width_of(b));
    const int height = std::max(height_of(a), height_of(b));
    render::Image placed_a;
    render::Image placed_b;
    const render::Image* pa = &a;
    const render::Image* pb = &b;
    if (width_of(a) != width || height_of(a) != height) {
        placed_a = placed(a, width, height);
        pa = &placed_a;
    }
    if (width_of(b) != width || height_of(b) != height) {
        placed_b = placed(b, width, height);
        pb = &placed_b;
    }
    int both = 0;
    int either = 0;
    const std::size_t pixels = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    for (std::size_t p = 0; p < pixels; ++p) {
        const bool sa = pa->pixels[(p * 4) + 3] >= kHalfAlpha;
        const bool sb = pb->pixels[(p * 4) + 3] >= kHalfAlpha;
        both += sa && sb ? 1 : 0;
        either += sa || sb ? 1 : 0;
    }
    if (either == 0) {
        return 1.0F;
    }
    if (both == 0) {
        return 0.0F;
    }
    return static_cast<float>(both) / static_cast<float>(either);
}

SheetCheck check_frames(const std::vector<render::Image>& frames, bool loop,
                        const std::vector<Rgba>& palette) {
    SheetCheck out;
    out.frames = static_cast<int>(frames.size());
    for (const render::Image& frame : frames) {
        out.cell_width = std::max(out.cell_width, width_of(frame));
        out.cell_height = std::max(out.cell_height, height_of(frame));
    }
    if (frames.empty()) {
        return out;
    }
    std::vector<render::Image> cells;
    std::vector<Shape> shapes;
    std::map<std::uint32_t, int> all_colors;
    std::map<std::uint32_t, int> first_colors;
    for (const Rgba& color : palette) {
        first_colors[key_of(color)] = 1;
    }
    std::vector<double> drift;
    for (std::size_t i = 0; i < frames.size(); ++i) {
        render::Image cell = placed(frames[i], out.cell_width, out.cell_height);
        shapes.push_back(shape_of(cell));
        std::map<std::uint32_t, int> colors;
        for (int y = 0; y < out.cell_height; ++y) {
            for (int x = 0; x < out.cell_width; ++x) {
                if (solid(cell, x, y)) {
                    ++colors[key_of(color_at(cell, x, y))];
                }
            }
        }
        cells.push_back(std::move(cell));
        if (i == 0 && palette.empty()) {
            first_colors = colors;
        }
        int foreign = 0;
        for (const auto& [key, count] : colors) {
            all_colors[key] += count;
            if (!first_colors.contains(key)) {
                foreign += count;
            }
        }
        const int total = shapes.back().count;
        drift.push_back(total > 0 ? static_cast<double>(foreign) / total : 0.0);
    }
    out.colors = static_cast<int>(all_colors.size());
    const double jump_limit = 0.15 * std::max(out.cell_width, out.cell_height);
    const auto add = [&out](int frame, std::string kind, double value, std::string message) {
        FrameIssue issue;
        issue.frame = frame;
        issue.kind = std::move(kind);
        issue.value = rounded(value);
        issue.message = std::move(message);
        out.issues.push_back(std::move(issue));
    };
    for (std::size_t i = 0; i < shapes.size(); ++i) {
        const int frame = static_cast<int>(i);
        if (shapes[i].count == 0) {
            add(frame, "empty", 0.0, "frame " + std::to_string(frame) + " has no opaque pixels");
        }
        out.max_palette_drift = std::max(out.max_palette_drift, drift[i]);
        if (drift[i] > 0.1) {
            add(frame, "palette", drift[i],
                "frame " + std::to_string(frame) + " has " + percent(drift[i]) +
                    " of its pixels in colors " +
                    (palette.empty() ? std::string("frame 0 lacks") : "the palette lacks"));
        }
    }
    const std::size_t pairs = loop && shapes.size() > 2 ? shapes.size() : shapes.size() - 1;
    double iou_sum = 0.0;
    int iou_count = 0;
    out.min_iou = 1.0;
    for (std::size_t p = 0; p < pairs; ++p) {
        const Shape& before = shapes[p];
        const std::size_t next = (p + 1) % shapes.size();
        const Shape& after = shapes[next];
        const int frame = static_cast<int>(next);
        const std::string pair =
            "frame " + std::to_string(frame) + " after frame " + std::to_string(p);
        if (before.count == 0 || after.count == 0) {
            continue;
        }
        const auto iou = static_cast<double>(silhouette_overlap(cells[p], cells[next]));
        iou_sum += iou;
        ++iou_count;
        out.min_iou = std::min(out.min_iou, iou);
        if (iou < 0.5) {
            add(frame, "silhouette", iou,
                pair + ": the shapes overlap by " + percent(iou) + "; a new pose or a new figure");
        }
        const double dx = after.center_x - before.center_x;
        const double dy = after.center_y - before.center_y;
        const double jump = std::sqrt(dx * dx + dy * dy);
        out.max_jump = std::max(out.max_jump, jump);
        if (jump > jump_limit) {
            add(frame, "jump", jump,
                pair + ": the shape's center moved " +
                    std::to_string(static_cast<int>(std::lround(jump))) + " px");
        }
        const double width_before = before.right - before.left + 1;
        const double width_after = after.right - after.left + 1;
        const double height_before = before.bottom - before.top + 1;
        const double height_after = after.bottom - after.top + 1;
        const double change = std::max(
            std::abs(width_after - width_before) / std::max(width_before, width_after),
            std::abs(height_after - height_before) / std::max(height_before, height_after));
        out.max_size_change = std::max(out.max_size_change, change);
        if (change > 0.25) {
            add(frame, "size", change,
                pair + ": the shape's size changed by " + percent(change) + " (" +
                    std::to_string(static_cast<int>(width_before)) + "x" +
                    std::to_string(static_cast<int>(height_before)) + " to " +
                    std::to_string(static_cast<int>(width_after)) + "x" +
                    std::to_string(static_cast<int>(height_after)) + ")");
        }
    }
    out.mean_iou = iou_count > 0 ? iou_sum / iou_count : 1.0;
    std::ranges::stable_sort(
        out.issues, [](const FrameIssue& a, const FrameIssue& b) { return a.frame < b.frame; });
    return out;
}

json::Value to_json(const SheetCheck& check) {
    json::Value out;
    out["frames"] = check.frames;
    out["cell"] = json::Array{check.cell_width, check.cell_height};
    out["min_iou"] = rounded(check.min_iou);
    out["mean_iou"] = rounded(check.mean_iou);
    out["max_jump"] = rounded(check.max_jump);
    out["max_size_change"] = rounded(check.max_size_change);
    out["colors"] = check.colors;
    out["max_palette_drift"] = rounded(check.max_palette_drift);
    json::Array issues;
    for (const FrameIssue& issue : check.issues) {
        json::Value item;
        item["frame"] = issue.frame;
        item["kind"] = issue.kind;
        item["value"] = issue.value;
        item["message"] = issue.message;
        issues.push_back(std::move(item));
    }
    out["issues"] = std::move(issues);
    out["consistent"] = check.issues.empty();
    return out;
}

std::string hex_color(Rgba color) {
    constexpr std::string_view kDigits = "0123456789abcdef";
    std::string out = "#";
    const std::size_t count = color[3] == 255 ? 3 : 4;
    for (std::size_t c = 0; c < count; ++c) {
        out += kDigits[color[c] >> 4U];
        out += kDigits[color[c] & 15U];
    }
    return out;
}

}
