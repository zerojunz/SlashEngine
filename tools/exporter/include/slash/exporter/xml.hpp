#pragma once

#include "slash/core/result.hpp"

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::exporter {

struct XmlElement {
    std::string name;
    std::vector<std::pair<std::string, std::string>> attributes;
    std::vector<XmlElement> children;
    std::string text;

    [[nodiscard]] const std::string* attribute(std::string_view attribute_name) const;
    [[nodiscard]] const XmlElement* child(std::string_view child_name) const;
    [[nodiscard]] std::string child_text(std::string_view child_name) const;
};

[[nodiscard]] Result<XmlElement> parse_xml(std::string_view text);

[[nodiscard]] std::string write_xml(const XmlElement& root);

[[nodiscard]] std::string xml_escaped(std::string_view text);

}
