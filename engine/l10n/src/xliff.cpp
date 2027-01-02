#include "slash/l10n/xliff.hpp"

#include "slash/core/text.hpp"
#include "slash/l10n/locale.hpp"

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::l10n {
namespace {

std::string xml_escape(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char c : text) {
        switch (c) {
        case '&':
            out.append("&amp;");
            break;
        case '<':
            out.append("&lt;");
            break;
        case '>':
            out.append("&gt;");
            break;
        case '"':
            out.append("&quot;");
            break;
        case '\'':
            out.append("&apos;");
            break;
        default:
            out.push_back(c);
            break;
        }
    }
    return out;
}

std::string xml_unescape(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    std::size_t i = 0;
    while (i < text.size()) {
        if (text[i] != '&') {
            out.push_back(text[i++]);
            continue;
        }
        const std::size_t semi = text.find(';', i + 1U);
        if (semi == std::string_view::npos) {
            out.push_back(text[i++]);
            continue;
        }
        const std::string_view ent = text.substr(i + 1U, semi - (i + 1U));
        if (ent == "amp") {
            out.push_back('&');
        } else if (ent == "lt") {
            out.push_back('<');
        } else if (ent == "gt") {
            out.push_back('>');
        } else if (ent == "quot") {
            out.push_back('"');
        } else if (ent == "apos") {
            out.push_back('\'');
        } else if (ent.size() >= 2U && ent[0] == '#') {
            std::uint32_t cp = 0;
            const bool hex = ent.size() >= 3U && (ent[1] == 'x' || ent[1] == 'X');
            const std::string_view digits = hex ? ent.substr(2U) : ent.substr(1U);
            const auto res =
                std::from_chars(digits.data(), digits.data() + digits.size(), cp, hex ? 16 : 10);
            if (res.ec == std::errc{} && res.ptr == digits.data() + digits.size() &&
                cp <= 0x10FFFFU) {
                const std::u32string u32(1U, static_cast<char32_t>(cp));
                out.append(to_utf8(u32));
            } else {
                out.append(text.substr(i, semi - i + 1U));
            }
        } else {
            out.append(text.substr(i, semi - i + 1U));
        }
        i = semi + 1U;
    }
    return out;
}

std::string find_attr(std::string_view tag_attrs, std::string_view attr_name) {
    std::size_t pos = 0;
    while (pos < tag_attrs.size()) {
        while (pos < tag_attrs.size() && (tag_attrs[pos] == ' ' || tag_attrs[pos] == '\t' ||
                                          tag_attrs[pos] == '\r' || tag_attrs[pos] == '\n')) {
            ++pos;
        }
        const std::size_t name_start = pos;
        while (pos < tag_attrs.size() && tag_attrs[pos] != '=' && tag_attrs[pos] != ' ' &&
               tag_attrs[pos] != '\t' && tag_attrs[pos] != '\r' && tag_attrs[pos] != '\n') {
            ++pos;
        }
        const std::string_view name = tag_attrs.substr(name_start, pos - name_start);
        while (pos < tag_attrs.size() && (tag_attrs[pos] == ' ' || tag_attrs[pos] == '\t')) {
            ++pos;
        }
        if (pos >= tag_attrs.size() || tag_attrs[pos] != '=') {
            continue;
        }
        ++pos;
        while (pos < tag_attrs.size() && (tag_attrs[pos] == ' ' || tag_attrs[pos] == '\t')) {
            ++pos;
        }
        if (pos >= tag_attrs.size() || (tag_attrs[pos] != '"' && tag_attrs[pos] != '\'')) {
            continue;
        }
        const char quote = tag_attrs[pos++];
        const std::size_t val_start = pos;
        const std::size_t val_end = tag_attrs.find(quote, val_start);
        if (val_end == std::string_view::npos) {
            break;
        }
        if (name == attr_name) {
            return xml_unescape(tag_attrs.substr(val_start, val_end - val_start));
        }
        pos = val_end + 1U;
    }
    return {};
}

struct XmlElement {
    std::string_view attrs;
    std::string_view body;
    std::size_t end_pos = 0;
};

std::optional<XmlElement> find_element(std::string_view xml, std::string_view tag_name,
                                       std::size_t start_pos) {
    const std::string open_prefix = "<" + std::string(tag_name);
    const std::string close_tag = "</" + std::string(tag_name) + ">";
    std::size_t pos = start_pos;
    while (pos < xml.size()) {
        const std::size_t found = xml.find(open_prefix, pos);
        if (found == std::string_view::npos) {
            return std::nullopt;
        }
        const std::size_t after = found + open_prefix.size();
        if (after < xml.size() && xml[after] != '>' && xml[after] != ' ' && xml[after] != '\t' &&
            xml[after] != '\r' && xml[after] != '\n' && xml[after] != '/') {
            pos = after;
            continue;
        }
        bool in_quote = false;
        char quote = '\0';
        std::size_t gt = after;
        while (gt < xml.size()) {
            if (in_quote) {
                if (xml[gt] == quote) {
                    in_quote = false;
                }
            } else if (xml[gt] == '"' || xml[gt] == '\'') {
                in_quote = true;
                quote = xml[gt];
            } else if (xml[gt] == '>') {
                break;
            }
            ++gt;
        }
        if (gt >= xml.size()) {
            return std::nullopt;
        }
        const bool self_closing = gt > after && xml[gt - 1U] == '/';
        const std::string_view attrs = xml.substr(after, (self_closing ? gt - 1U : gt) - after);
        if (self_closing) {
            return XmlElement{attrs, {}, gt + 1U};
        }
        const std::size_t close = xml.find(close_tag, gt + 1U);
        if (close == std::string_view::npos) {
            return std::nullopt;
        }
        return XmlElement{attrs, xml.substr(gt + 1U, close - (gt + 1U)), close + close_tag.size()};
    }
    return std::nullopt;
}

std::string strip_inline_tags(std::string_view xml) {
    std::string out;
    out.reserve(xml.size());
    std::size_t i = 0;
    while (i < xml.size()) {
        if (xml[i] == '<') {
            const std::size_t gt = xml.find('>', i + 1U);
            if (gt == std::string_view::npos) {
                break;
            }
            i = gt + 1U;
            continue;
        }
        out.push_back(xml[i++]);
    }
    return xml_unescape(out);
}

int line_at(std::string_view xml, std::size_t pos) noexcept {
    int line = 1;
    const std::size_t end = std::min(pos, xml.size());
    for (std::size_t i = 0; i < end; ++i) {
        if (xml[i] == '\n') {
            ++line;
        }
    }
    return line;
}

}

Result<TranslationFile> read_xliff(std::string_view xml) {
    const auto root = find_element(xml, "xliff", 0U);
    if (!root) {
        return make_error(ErrorCode::InvalidArgument, "missing <xliff> root element");
    }
    const std::string version = find_attr(root->attrs, "version");
    const bool is_v2 = version.starts_with("2.");
    const std::string root_trg = find_attr(root->attrs, "trgLang");

    TranslationFile out;
    std::map<std::string, Translation, std::less<>> by_locale;

    auto get_translation = [&](std::string_view loc) -> Translation& {
        std::string standard = standardize_locale(loc);
        if (standard.empty()) {
            standard = "en";
        }
        auto [it, inserted] = by_locale.try_emplace(standard);
        if (inserted) {
            it->second.set_locale(standard);
        }
        return it->second;
    };

    std::size_t file_pos = 0;
    while (const auto file_el = find_element(root->body, "file", file_pos)) {
        file_pos = file_el->end_pos;
        const std::string target_lang =
            is_v2 ? root_trg : find_attr(file_el->attrs, "target-language");
        const std::string source_lang = is_v2 ? find_attr(root->attrs, "srcLang")
                                              : find_attr(file_el->attrs, "source-language");
        const std::string active_locale = !target_lang.empty() ? target_lang : source_lang;
        Translation& tr = get_translation(active_locale);

        if (is_v2) {
            std::size_t unit_pos = 0;
            while (const auto unit = find_element(file_el->body, "unit", unit_pos)) {
                unit_pos = unit->end_pos;
                std::string context = find_attr(unit->attrs, "name");
                if (context.empty()) {
                    context = find_attr(unit->attrs, "type");
                }
                std::size_t seg_pos = 0;
                while (const auto seg = find_element(unit->body, "segment", seg_pos)) {
                    seg_pos = seg->end_pos;
                    const auto src = find_element(seg->body, "source", 0U);
                    const auto trg = find_element(seg->body, "target", 0U);
                    if (!src) {
                        out.problems.push_back(
                            {line_at(xml, static_cast<std::size_t>(seg->body.data() - xml.data())),
                             "XLIFF 2.0 <segment> missing <source>"});
                        continue;
                    }
                    const std::string source_text = strip_inline_tags(src->body);
                    const std::string target_text =
                        trg ? strip_inline_tags(trg->body) : std::string();
                    if (!source_text.empty() && !target_text.empty()) {
                        tr.add_message(source_text, target_text, context);
                    }
                }
            }
        } else {
            std::size_t tu_pos = 0;
            while (const auto tu = find_element(file_el->body, "trans-unit", tu_pos)) {
                tu_pos = tu->end_pos;
                std::string context = find_attr(tu->attrs, "resname");
                const auto src = find_element(tu->body, "source", 0U);
                const auto trg = find_element(tu->body, "target", 0U);
                if (!src) {
                    out.problems.push_back(
                        {line_at(xml, static_cast<std::size_t>(tu->body.data() - xml.data())),
                         "XLIFF 1.2 <trans-unit> missing <source>"});
                    continue;
                }
                const std::string source_text = strip_inline_tags(src->body);
                const std::string target_text = trg ? strip_inline_tags(trg->body) : std::string();
                if (!source_text.empty() && !target_text.empty()) {
                    tr.add_message(source_text, target_text, context);
                }
            }
        }
    }

    for (auto& [loc, tr] : by_locale) {
        (void)loc;
        out.translations.push_back(std::move(tr));
    }
    return out;
}

std::string write_xliff_12(const Translation& translation, std::string_view source_locale,
                           std::string_view original) {
    std::string out;
    out.append("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
    out.append("<xliff version=\"1.2\" xmlns=\"urn:oasis:names:tc:xliff:document:1.2\">\n");
    out.append("  <file original=\"" + xml_escape(original) + "\" source-language=\"" +
               xml_escape(source_locale) + "\" target-language=\"" +
               xml_escape(translation.locale()) + "\" datatype=\"plaintext\">\n");
    out.append("    <body>\n");
    std::size_t id = 1U;
    for (const auto& [key, forms] : translation.messages()) {
        if (forms.empty()) {
            continue;
        }
        out.append("      <trans-unit id=\"" + std::to_string(id++) + "\"");
        if (!key.first.empty()) {
            out.append(" resname=\"" + xml_escape(key.first) + "\"");
        }
        out.append(">\n");
        out.append("        <source>" + xml_escape(key.second) + "</source>\n");
        out.append("        <target>" + xml_escape(forms.front()) + "</target>\n");
        out.append("      </trans-unit>\n");
    }
    out.append("    </body>\n");
    out.append("  </file>\n");
    out.append("</xliff>\n");
    return out;
}

std::string write_xliff_20(const Translation& translation, std::string_view source_locale,
                           std::string_view file_id) {
    std::string out;
    out.append("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
    out.append("<xliff version=\"2.0\" xmlns=\"urn:oasis:names:tc:xliff:document:2.0\" "
               "srcLang=\"" +
               xml_escape(source_locale) + "\" trgLang=\"" + xml_escape(translation.locale()) +
               "\">\n");
    out.append("  <file id=\"" + xml_escape(file_id) + "\">\n");
    std::size_t id = 1U;
    for (const auto& [key, forms] : translation.messages()) {
        if (forms.empty()) {
            continue;
        }
        out.append("    <unit id=\"" + std::to_string(id++) + "\"");
        if (!key.first.empty()) {
            out.append(" name=\"" + xml_escape(key.first) + "\"");
        }
        out.append(">\n");
        out.append("      <segment>\n");
        out.append("        <source>" + xml_escape(key.second) + "</source>\n");
        out.append("        <target>" + xml_escape(forms.front()) + "</target>\n");
        out.append("      </segment>\n");
        out.append("    </unit>\n");
    }
    out.append("  </file>\n");
    out.append("</xliff>\n");
    return out;
}

}
