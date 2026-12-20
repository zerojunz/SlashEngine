// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
// https://github.com/godotengine/godot/blob/master/scene/resources/bit_map.cpp

#include "slash/canvas/bitmap.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

namespace slash::canvas {
namespace {

struct Point {
    double x;
    double y;
};

struct GridPoint {
    int x;
    int y;
};

enum class Dir : std::uint8_t { Up, Down, Left, Right };

GridPoint step_delta(Dir dir) {
    switch (dir) {
    case Dir::Up:
        return {0, -1};
    case Dir::Down:
        return {0, 1};
    case Dir::Left:
        return {-1, 0};
    case Dir::Right:
        return {1, 0};
    }
    return {0, 0};
}

bool at_mask(const std::vector<std::uint8_t>& mask, int width, int height, int x, int y) {
    if (x < 0 || y < 0 || x >= width || y >= height) {
        return false;
    }
    const auto index =
        static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x);
    return mask[index] != 0;
}

Dir next_direction(unsigned state, Dir prev) {
    switch (state) {
    case 1:
    case 5:
    case 13:
        return Dir::Up;
    case 2:
    case 3:
    case 7:
        return Dir::Right;
    case 4:
    case 12:
    case 14:
        return Dir::Left;
    case 8:
    case 10:
    case 11:
        return Dir::Down;
    case 6:
        return prev == Dir::Up ? Dir::Left : Dir::Right;
    case 9:
        return prev == Dir::Right ? Dir::Up : Dir::Down;
    default:
        return prev;
    }
}

std::vector<Point> march_square(const std::vector<std::uint8_t>& mask, int width, int height,
                                int start_x, int start_y) {
    std::vector<Point> contour;
    int vx = start_x;
    int vy = start_y;
    Dir prev = Dir::Left;
    const std::size_t max_steps =
        static_cast<std::size_t>(width + 1) * static_cast<std::size_t>(height + 1) * 4 + 4;

    for (std::size_t step = 0; step < max_steps; ++step) {
        const unsigned tl = at_mask(mask, width, height, vx - 1, vy - 1) ? 1U : 0U;
        const unsigned tr = at_mask(mask, width, height, vx, vy - 1) ? 2U : 0U;
        const unsigned bl = at_mask(mask, width, height, vx - 1, vy) ? 4U : 0U;
        const unsigned br = at_mask(mask, width, height, vx, vy) ? 8U : 0U;
        const unsigned state = tl | tr | bl | br;
        if (state == 0U || state == 15U) {
            break;
        }
        const Dir next = next_direction(state, prev);
        if (next != prev) {
            contour.push_back(Point{static_cast<double>(vx), static_cast<double>(vy)});
        }
        const GridPoint delta = step_delta(next);
        vx += delta.x;
        vy += delta.y;
        prev = next;
        if (vx == start_x && vy == start_y) {
            break;
        }
    }
    return contour;
}

void erase_component(std::vector<std::uint8_t>& mask, int width, int height, int start_x,
                     int start_y) {
    std::vector<GridPoint> stack;
    stack.push_back(GridPoint{start_x, start_y});
    const auto mark_erased = [&](int x, int y) {
        const auto index = static_cast<std::size_t>(y) * static_cast<std::size_t>(width) +
                           static_cast<std::size_t>(x);
        mask[index] = 0;
    };
    mark_erased(start_x, start_y);

    while (!stack.empty()) {
        const GridPoint cur = stack.back();
        stack.pop_back();
        constexpr GridPoint kNeighbors[4] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
        for (const GridPoint& offset : kNeighbors) {
            const int nx = cur.x + offset.x;
            const int ny = cur.y + offset.y;
            if (at_mask(mask, width, height, nx, ny)) {
                mark_erased(nx, ny);
                stack.push_back(GridPoint{nx, ny});
            }
        }
    }
}

double dist_sq(const Point& a, const Point& b) {
    const double dx = a.x - b.x;
    const double dy = a.y - b.y;
    return dx * dx + dy * dy;
}

double perpendicular_distance(const Point& p, const Point& a, const Point& b) {
    const double dx = b.x - a.x;
    const double dy = b.y - a.y;
    const double len_sq = dx * dx + dy * dy;
    if (len_sq <= 1e-12) {
        return std::hypot(p.x - a.x, p.y - a.y);
    }
    const double t = std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / len_sq, 0.0, 1.0);
    return std::hypot(p.x - (a.x + t * dx), p.y - (a.y + t * dy));
}

std::vector<Point> rdp_open(const std::vector<Point>& points, double epsilon) {
    const std::size_t n = points.size();
    if (n <= 2) {
        return points;
    }
    std::vector<std::uint8_t> keep(n, 0);
    keep[0] = 1;
    keep[n - 1] = 1;

    std::vector<std::pair<std::size_t, std::size_t>> stack;
    stack.emplace_back(0, n - 1);

    while (!stack.empty()) {
        const auto [first, last] = stack.back();
        stack.pop_back();
        if (last <= first + 1) {
            continue;
        }
        double max_dist = 0.0;
        std::size_t max_index = first;
        for (std::size_t i = first + 1; i < last; ++i) {
            const double d = perpendicular_distance(points[i], points[first], points[last]);
            if (d > max_dist) {
                max_dist = d;
                max_index = i;
            }
        }
        if (max_dist > epsilon) {
            keep[max_index] = 1;
            stack.emplace_back(first, max_index);
            stack.emplace_back(max_index, last);
        }
    }

    std::vector<Point> result;
    for (std::size_t i = 0; i < n; ++i) {
        if (keep[i] != 0) {
            result.push_back(points[i]);
        }
    }
    return result;
}

std::vector<Point> simplify_closed(const std::vector<Point>& contour, float epsilon) {
    const std::size_t n = contour.size();
    if (n < 3) {
        return {};
    }
    const double tol = std::max(0.0, static_cast<double>(epsilon));

    std::size_t far_a = 0;
    double best_sq = -1.0;
    for (std::size_t i = 0; i < n; ++i) {
        const double d = dist_sq(contour[0], contour[i]);
        if (d > best_sq) {
            best_sq = d;
            far_a = i;
        }
    }
    std::size_t far_b = far_a;
    best_sq = -1.0;
    for (std::size_t i = 0; i < n; ++i) {
        const double d = dist_sq(contour[far_a], contour[i]);
        if (d > best_sq) {
            best_sq = d;
            far_b = i;
        }
    }
    if (far_a == far_b) {
        return contour;
    }

    std::vector<Point> half1;
    for (std::size_t i = far_a;; i = (i + 1) % n) {
        half1.push_back(contour[i]);
        if (i == far_b) {
            break;
        }
    }
    std::vector<Point> half2;
    for (std::size_t i = far_b;; i = (i + 1) % n) {
        half2.push_back(contour[i]);
        if (i == far_a) {
            break;
        }
    }

    const std::vector<Point> simp1 = rdp_open(half1, tol);
    const std::vector<Point> simp2 = rdp_open(half2, tol);

    std::vector<Point> merged;
    merged.reserve(simp1.size() + simp2.size());
    for (std::size_t i = 0; i + 1 < simp1.size(); ++i) {
        merged.push_back(simp1[i]);
    }
    for (std::size_t i = 0; i + 1 < simp2.size(); ++i) {
        merged.push_back(simp2[i]);
    }
    if (merged.size() < 3) {
        return contour;
    }

    bool removed = true;
    while (removed && merged.size() > 3) {
        removed = false;
        const std::size_t m = merged.size();
        for (std::size_t i = 0; i < m; ++i) {
            const Point& prev = merged[(i + m - 1) % m];
            const Point& cur = merged[i];
            const Point& next = merged[(i + 1) % m];
            if (perpendicular_distance(cur, prev, next) <= 1e-9) {
                merged.erase(merged.begin() + static_cast<std::ptrdiff_t>(i));
                removed = true;
                break;
            }
        }
    }
    return merged;
}

double signed_area(const std::vector<Point>& polygon) {
    double sum = 0.0;
    const std::size_t n = polygon.size();
    for (std::size_t i = 0; i < n; ++i) {
        const Point& a = polygon[i];
        const Point& b = polygon[(i + 1) % n];
        sum += a.x * b.y - b.x * a.y;
    }
    return 0.5 * sum;
}

struct PolygonEntry {
    std::vector<Point> points;
    double abs_area;
    double min_y;
    double min_x;
};

}

std::vector<std::vector<Vec2>> opaque_to_polygons(const render::Image& image, float epsilon,
                                                  std::uint8_t alpha) {
    if (image.width == 0 || image.height == 0) {
        return {};
    }
    const auto width_sz = static_cast<std::size_t>(image.width);
    const auto height_sz = static_cast<std::size_t>(image.height);
    if (width_sz > static_cast<std::size_t>(std::numeric_limits<int>::max() - 1) ||
        height_sz > static_cast<std::size_t>(std::numeric_limits<int>::max() - 1)) {
        return {};
    }
    if (image.pixels.size() / 4 / width_sz < height_sz) {
        return {};
    }

    const int width = static_cast<int>(image.width);
    const int height = static_cast<int>(image.height);
    std::vector<std::uint8_t> mask(width_sz * height_sz, 0);
    for (std::size_t i = 0; i < width_sz * height_sz; ++i) {
        const std::uint8_t a = image.pixels[i * 4 + 3];
        const bool opaque = alpha > 0 ? a >= alpha : a > 0;
        mask[i] = opaque ? 1U : 0U;
    }

    std::vector<PolygonEntry> entries;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            if (!at_mask(mask, width, height, x, y)) {
                continue;
            }
            const std::vector<Point> raw = march_square(mask, width, height, x, y);
            erase_component(mask, width, height, x, y);
            std::vector<Point> simplified = simplify_closed(raw, epsilon);
            if (simplified.size() < 3) {
                continue;
            }
            const double area = signed_area(simplified);
            const double abs_area = std::abs(area);
            if (abs_area <= 1e-9) {
                continue;
            }
            if (area > 0.0) {
                std::reverse(simplified.begin(), simplified.end());
            }
            double min_x = simplified[0].x;
            double min_y = simplified[0].y;
            for (const Point& p : simplified) {
                min_x = std::min(min_x, p.x);
                min_y = std::min(min_y, p.y);
            }
            entries.push_back(PolygonEntry{std::move(simplified), abs_area, min_y, min_x});
        }
    }

    std::stable_sort(entries.begin(), entries.end(),
                     [](const PolygonEntry& a, const PolygonEntry& b) {
                         if (a.abs_area != b.abs_area) {
                             return a.abs_area > b.abs_area;
                         }
                         if (a.min_y != b.min_y) {
                             return a.min_y < b.min_y;
                         }
                         return a.min_x < b.min_x;
                     });

    std::vector<std::vector<Vec2>> result;
    result.reserve(entries.size());
    for (const PolygonEntry& entry : entries) {
        std::vector<Vec2> poly;
        poly.reserve(entry.points.size());
        for (const Point& p : entry.points) {
            poly.push_back(Vec2{static_cast<real_t>(p.x), static_cast<real_t>(p.y)});
        }
        result.push_back(std::move(poly));
    }
    return result;
}

}
