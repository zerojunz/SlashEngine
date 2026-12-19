
#include "slash/accessibility/accessibility.hpp"

namespace slash::accessibility {

bool available() {
    return false;
}

std::unique_ptr<Backend>
Backend::attach(SDL_Window* ,
                std::string ) { // NOLINT(performance-unnecessary-value-param)
    return nullptr;
}

}
