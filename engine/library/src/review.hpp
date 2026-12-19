#pragma once


#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/render/image.hpp"
#include "slash/scene3d/model.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace slash::library::review {

struct Views {
    std::uint32_t count = 4;
    std::uint32_t size = 256;
};

[[nodiscard]] Result<std::vector<render::Image>>
turntable(command::Session& session, const std::string& root, const std::string& path,
          const scene3d::Bounds& bounds, const Views& views);

struct Verdict {
    bool matches = false;
    json::Array problems;
    std::int64_t unverified = 0;
    std::string model;
    bool replayed = false;
};

[[nodiscard]] Result<Verdict> ask(command::Session& session, const std::string& role,
                                  const std::string& request, const std::string& facts,
                                  const std::vector<render::Image>& views);

}
