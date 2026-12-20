#include "slash/command/generators.hpp"

#include <optional>
#include <utility>

namespace slash::command {
namespace {

std::optional<Generators>& slot() {
    static std::optional<Generators> stored;
    return stored;
}

}

void set_generators(Generators generators) {
    slot() = std::move(generators);
}

void clear_generators() {
    slot().reset();
}

const Generators* generators() {
    std::optional<Generators>& stored = slot();
    return stored ? &*stored : nullptr;
}

}
