#include "slash/core/jobs.hpp"
#include "slash/render/perceptual.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace render = slash::render;
using slash::Vec4;

namespace {

render::Image solid_image(std::uint32_t w, std::uint32_t h, std::uint8_t r, std::uint8_t g,
                          std::uint8_t b, std::uint8_t a = 255) {
    render::Image img;
    img.width = w;
    img.height = h;
    img.srgb = true;
    img.pixels.resize(static_cast<std::size_t>(w) * h * 4U);
    for (std::size_t i = 0; i < static_cast<std::size_t>(w) * h; ++i) {
        img.pixels[(i * 4U) + 0U] = r;
        img.pixels[(i * 4U) + 1U] = g;
        img.pixels[(i * 4U) + 2U] = b;
        img.pixels[(i * 4U) + 3U] = a;
    }
    return img;
}

bool double_bit_eq(double a, double b) {
    std::uint64_t ua = 0;
    std::uint64_t ub = 0;
    std::memcpy(&ua, &a, sizeof(ua));
    std::memcpy(&ub, &b, sizeof(ub));
    return ua == ub;
}

}

TEST_CASE("perceptual_difference: identical, 1/255, region mask, edge shift vs removal, and "
          "thread invariance") {
    const double ppd = render::pixels_per_degree(3840, 36.0, 50.0);
    CHECK(ppd == doctest::Approx(96.97).epsilon(0.01));

    const std::uint32_t w = 64;
    const std::uint32_t h = 64;
    render::Image regions = solid_image(w, h, 255, 0, 0);
    for (std::uint32_t y = 0; y < h; ++y) {
        for (std::uint32_t x = w / 2U; x < w; ++x) {
            const std::size_t off = ((static_cast<std::size_t>(y) * w) + x) * 4U;
            regions.pixels[off + 0U] = 0;
            regions.pixels[off + 1U] = 255;
            regions.pixels[off + 2U] = 0;
            regions.pixels[off + 3U] = 255;
        }
    }
    const std::vector<std::pair<std::string, Vec4>> colors = {
        {"left", {1.0F, 0.0F, 0.0F, 1.0F}},
        {"right", {0.0F, 1.0F, 0.0F, 1.0F}},
    };

    const render::Image grey = solid_image(w, h, 128, 128, 128);
    {
        const auto same = render::perceptual_difference(grey, grey, regions, colors, 40.0);
        REQUIRE(same.size() == 2U);
        CHECK(same[0].pixels == (w * h) / 2U);
        CHECK(same[1].pixels == (w * h) / 2U);
        CHECK(same[0].mean == 0.0);
        CHECK(same[0].p95 == 0.0);
        CHECK(same[1].mean == 0.0);
        CHECK(same[1].p95 == 0.0);
    }

    {
        const render::Image plus1 = solid_image(w, h, 129, 129, 129);
        const auto small = render::perceptual_difference(grey, plus1, regions, colors, 40.0);
        REQUIRE(small.size() == 2U);
        CHECK(small[0].mean > 0.0);
        CHECK(small[0].mean < 0.005);
        CHECK(small[1].mean < 0.005);
    }

    {
        render::Image left_red = grey;
        for (std::uint32_t y = 0; y < h; ++y) {
            for (std::uint32_t x = 0; x < w / 2U; ++x) {
                const std::size_t off = ((static_cast<std::size_t>(y) * w) + x) * 4U;
                left_red.pixels[off + 0U] = 255;
                left_red.pixels[off + 1U] = 0;
                left_red.pixels[off + 2U] = 0;
            }
        }
        render::Image mask_split = solid_image(w, h, 0, 0, 0);
        for (std::uint32_t y = 0; y < h; ++y) {
            for (std::uint32_t x = 0; x < 24U; ++x) {
                const std::size_t off = ((static_cast<std::size_t>(y) * w) + x) * 4U;
                mask_split.pixels[off + 0U] = 255;
            }
            for (std::uint32_t x = 40U; x < w; ++x) {
                const std::size_t off = ((static_cast<std::size_t>(y) * w) + x) * 4U;
                mask_split.pixels[off + 1U] = 255;
            }
        }
        const auto diff = render::perceptual_difference(grey, left_red, mask_split, colors, 40.0);
        REQUIRE(diff.size() == 2U);
        CHECK(diff[0].mean > 0.9);
        CHECK(diff[1].mean == 0.0);
    }

    {
        render::Image edge_a = solid_image(w, h, 100, 100, 100);
        render::Image edge_shift = solid_image(w, h, 100, 100, 100);
        const render::Image edge_removed = solid_image(w, h, 100, 100, 100);
        for (std::uint32_t y = 0; y < h; ++y) {
            for (std::uint32_t x = 32U; x < w; ++x) {
                const std::size_t off = ((static_cast<std::size_t>(y) * w) + x) * 4U;
                edge_a.pixels[off + 0U] = 220;
                edge_a.pixels[off + 1U] = 220;
                edge_a.pixels[off + 2U] = 220;
            }
            for (std::uint32_t x = 33U; x < w; ++x) {
                const std::size_t off = ((static_cast<std::size_t>(y) * w) + x) * 4U;
                edge_shift.pixels[off + 0U] = 220;
                edge_shift.pixels[off + 1U] = 220;
                edge_shift.pixels[off + 2U] = 220;
            }
        }
        const render::Image full_mask = solid_image(w, h, 255, 0, 0);
        const std::vector<std::pair<std::string, Vec4>> one = {{"all", {1.0F, 0.0F, 0.0F, 1.0F}}};
        const auto shifted =
            render::perceptual_difference(edge_a, edge_shift, full_mask, one, 40.0);
        const auto removed =
            render::perceptual_difference(edge_a, edge_removed, full_mask, one, 40.0);
        CHECK(shifted[0].mean < removed[0].mean);
        CHECK(shifted[0].mean > 0.0);

        slash::jobs::Pool p0(0);
        slash::jobs::Pool p4(4);
        const auto r0 =
            render::perceptual_difference(edge_a, edge_shift, full_mask, one, 40.0, &p0);
        const auto r4 =
            render::perceptual_difference(edge_a, edge_shift, full_mask, one, 40.0, &p4);
        CHECK(double_bit_eq(r0[0].mean, r4[0].mean));
        CHECK(double_bit_eq(r0[0].p95, r4[0].p95));
        CHECK(r0[0].pixels == r4[0].pixels);
    }
}
