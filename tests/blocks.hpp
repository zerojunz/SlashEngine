#pragma once

#include "slash/render/device.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace slash::test {

using Rgba = std::array<std::uint8_t, 4>;

inline std::array<std::uint8_t, 16> bc7_block(Rgba color) {
    std::array<std::uint8_t, 16> block{};
    std::size_t bit = 0;
    const auto put = [&](std::uint32_t value, std::size_t bits) {
        for (std::size_t i = 0; i < bits; ++i, ++bit) {
            if (((value >> i) & 1U) != 0) {
                block.at(bit / 8) |= static_cast<std::uint8_t>(1U << (bit % 8));
            }
        }
    };
    put(1U << 6U, 7);
    for (const std::uint8_t channel : color) {
        put(channel >> 1U, 7);
        put(channel >> 1U, 7);
    }
    put(color[0] & 1U, 1);
    put(color[0] & 1U, 1);
    return block;
}

inline std::array<std::uint8_t, 16> astc_block(Rgba color) {
    std::array<std::uint8_t, 16> block{0xFC, 0xFD, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    for (std::size_t i = 0; i < 4; ++i) {
        block.at(8 + (i * 2)) = color.at(i);
        block.at(9 + (i * 2)) = color.at(i);
    }
    return block;
}

inline std::vector<std::uint8_t> quadrant_blocks(render::TextureFormat format,
                                                 const std::array<Rgba, 4>& colors) {
    std::vector<std::uint8_t> out;
    for (const Rgba& color : colors) {
        const auto block =
            format == render::TextureFormat::Bc7 ? bc7_block(color) : astc_block(color);
        out.insert(out.end(), block.begin(), block.end());
    }
    return out;
}

inline std::vector<std::uint8_t> quadrant_pixels(const std::array<Rgba, 4>& colors) {
    std::vector<std::uint8_t> out;
    for (std::size_t y = 0; y < 8; ++y) {
        for (std::size_t x = 0; x < 8; ++x) {
            const Rgba& color = colors.at(((y / 4) * 2) + (x / 4));
            out.insert(out.end(), color.begin(), color.end());
        }
    }
    return out;
}

}
