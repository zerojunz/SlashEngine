#pragma once

#include "common.hpp"

#include "slash/importer/scripts.hpp"
#include "slash/world/component_registry.hpp"

#include <functional>
#include <map>
#include <set>
#include <string>

namespace slash::importer {

struct Skeleton {
    Script script;
    std::string code;
    bool kept = false;
};

class Skeletons {
public:
    explicit Skeletons(const Existing& existing);

    Skeleton& add(const std::string& source, Script script, world::ComponentRegistry& components);

    [[nodiscard]] Skeleton* find(const std::string& source);
    [[nodiscard]] const Skeleton* find(const std::string& source) const;
    [[nodiscard]] bool empty() const { return skeletons_.empty(); }
    [[nodiscard]] const std::string& folder() const { return folder_; }
    [[nodiscard]] std::map<std::string, Skeleton>& all() { return skeletons_; }

    std::string write(const std::function<void(std::string, std::string)>& add_file,
                      Problems& problems) const;

private:
    const Existing& existing_;
    std::string folder_;
    std::set<std::string> components_taken_;
    std::set<std::string> systems_taken_;
    std::set<std::string> namespaces_taken_{"scripts", "module"};
    std::map<std::string, Skeleton> skeletons_;
};

}
