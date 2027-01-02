#include "slash/l10n/xliff.hpp"

#include "slash/core/text.hpp"
#include "slash/l10n/locale.hpp"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::l10n {
namespace {

bool is_xml_ws(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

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
            const bool valid_xml_cp = cp > 0U && cp <= 0x10FFFFU && (cp < 0xD800U || cp > 0xDFFFU);
            if (res.ec == std::errc{} && res.ptr == digits.data() + digits.size() && valid_xml_cp) {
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
        while (pos < tag_attrs.size() && is_xml_ws(tag_attrs[pos])) {
            ++pos;
        }
        const std::size_t name_start = pos;
        while (pos < tag_attrs.size() && tag_attrs[pos] != '=' && !is_xml_ws(tag_attrs[pos])) {
            ++pos;
        }
        const std::string_view name = tag_attrs.substr(name_start, pos - name_start);
        while (pos < tag_attrs.size() && is_xml_ws(tag_attrs[pos])) {
            ++pos;
        }
        if (pos >= tag_attrs.size() || tag_attrs[pos] != '=') {
            continue;
        }
        ++pos;
        while (pos < tag_attrs.size() && is_xml_ws(tag_attrs[pos])) {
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
    std::size_t open_pos = 0;
    std::size_t body_pos = 0;
    std::size_t end_pos = 0;
};

struct ElementSearch {
    std::optional<XmlElement> element;
    bool unclosed = false;
    std::size_t unclosed_pos = 0;
};

std::size_t skip_ignored_markup(std::string_view xml, std::size_t pos) noexcept {
    if (xml.substr(pos).starts_with("<!--")) {
        const std::size_t end = xml.find("-->", pos + 4U);
        return end == std::string_view::npos ? xml.size() : end + 3U;
    }
    if (xml.substr(pos).starts_with("<![CDATA[")) {
        const std::size_t end = xml.find("]]>", pos + 9U);
        return end == std::string_view::npos ? xml.size() : end + 3U;
    }
    if (xml.substr(pos).starts_with("<?")) {
        const std::size_t end = xml.find("?>", pos + 2U);
        return end == std::string_view::npos ? xml.size() : end + 2U;
    }
    return pos;
}

std::size_t find_tag_close(std::string_view xml, std::size_t pos) noexcept {
    bool in_quote = false;
    char quote = '\0';
    while (pos < xml.size()) {
        if (in_quote) {
            if (xml[pos] == quote) {
                in_quote = false;
            }
        } else if (xml[pos] == '"' || xml[pos] == '\'') {
            in_quote = true;
            quote = xml[pos];
        } else if (xml[pos] == '>') {
            return pos;
        }
        ++pos;
    }
    return std::string_view::npos;
}

std::size_t find_closing_tag(std::string_view xml, std::string_view tag_name,
                             std::size_t start_pos) noexcept {
    std::size_t pos = start_pos;
    while (pos < xml.size()) {
        const std::size_t lt = xml.find('<', pos);
        if (lt == std::string_view::npos) {
            return std::string_view::npos;
        }
        const std::size_t skipped = skip_ignored_markup(xml, lt);
        if (skipped != lt) {
            pos = skipped;
            continue;
        }
        if (lt + 2U + tag_name.size() < xml.size() && xml[lt + 1U] == '/' &&
            xml.substr(lt + 2U, tag_name.size()) == tag_name) {
            std::size_t p = lt + 2U + tag_name.size();
            while (p < xml.size() && is_xml_ws(xml[p])) {
                ++p;
            }
            if (p < xml.size() && xml[p] == '>') {
                return lt;
            }
        }
        pos = lt + 1U;
    }
    return std::string_view::npos;
}

ElementSearch find_element(std::string_view xml, std::string_view tag_name, std::size_t start_pos) {
    std::size_t pos = start_pos;
    while (pos < xml.size()) {
        const std::size_t lt = xml.find('<', pos);
        if (lt == std::string_view::npos) {
            return {};
        }
        const std::size_t skipped = skip_ignored_markup(xml, lt);
        if (skipped != lt) {
            pos = skipped;
            continue;
        }
        if (lt + 1U + tag_name.size() <= xml.size() &&
            xml.substr(lt + 1U, tag_name.size()) == tag_name) {
            const std::size_t after = lt + 1U + tag_name.size();
            if (after == xml.size() ||
                (xml[after] != '>' && !is_xml_ws(xml[after]) && xml[after] != '/')) {
                pos = after;
                continue;
            }
            const std::size_t gt = find_tag_close(xml, after);
            if (gt == std::string_view::npos) {
                return {std::nullopt, true, lt};
            }
            const bool self_closing = gt > after && xml[gt - 1U] == '/';
            const std::string_view attrs = xml.substr(after, (self_closing ? gt - 1U : gt) - after);
            if (self_closing) {
                return {XmlElement{attrs, {}, lt, gt + 1U, gt + 1U}, false, 0U};
            }
            const std::size_t close = find_closing_tag(xml, tag_name, gt + 1U);
            if (close == std::string_view::npos) {
                return {std::nullopt, true, lt};
            }
            const std::size_t close_gt = xml.find('>', close + 2U + tag_name.size());
            const std::size_t end_pos =
                close_gt == std::string_view::npos ? xml.size() : close_gt + 1U;
            return {XmlElement{attrs, xml.substr(gt + 1U, close - (gt + 1U)), lt, gt + 1U, end_pos},
                    false, 0U};
        }
        pos = lt + 1U;
    }
    return {};
}

std::string strip_inline_tags(std::string_view xml, bool* malformed_out = nullptr) {
    std::string out;
    out.reserve(xml.size());
    std::string pending;
    auto flush_pending = [&]() {
        if (!pending.empty()) {
            out.append(xml_unescape(pending));
            pending.clear();
        }
    };
    std::size_t i = 0;
    while (i < xml.size()) {
        if (xml[i] == '<') {
            if (xml.substr(i).starts_with("<![CDATA[")) {
                flush_pending();
                const std::size_t end = xml.find("]]>", i + 9U);
                if (end == std::string_view::npos) {
                    if (malformed_out != nullptr) {
                        *malformed_out = true;
                    }
                    break;
                }
                out.append(xml.substr(i + 9U, end - (i + 9U)));
                i = end + 3U;
                continue;
            }
            if (xml.substr(i).starts_with("<!--")) {
                const std::size_t end = xml.find("-->", i + 4U);
                if (end == std::string_view::npos) {
                    if (malformed_out != nullptr) {
                        *malformed_out = true;
                    }
                    break;
                }
                i = end + 3U;
                continue;
            }
            const std::size_t gt = find_tag_close(xml, i + 1U);
            if (gt == std::string_view::npos) {
                if (malformed_out != nullptr) {
                    *malformed_out = true;
                }
                break;
            }
            const bool self_closing = gt > i + 1U && xml[gt - 1U] == '/';
            const std::string_view tag_body = xml.substr(i + 1U, gt - (i + 1U));
            const bool is_ph =
                !self_closing && tag_body.size() >= 2U && tag_body.substr(0U, 2U) == "ph" &&
                (tag_body.size() == 2U || is_xml_ws(tag_body[2]) || tag_body[2] == '/');
            if (is_ph) {
                const std::size_t close_ph = find_closing_tag(xml, "ph", gt + 1U);
                if (close_ph == std::string_view::npos) {
                    if (malformed_out != nullptr) {
                        *malformed_out = true;
                    }
                    break;
                }
                const std::size_t close_gt = xml.find('>', close_ph + 4U);
                i = close_gt == std::string_view::npos ? xml.size() : close_gt + 1U;
                continue;
            }
            i = gt + 1U;
            continue;
        }
        pending.push_back(xml[i++]);
    }
    flush_pending();
    return out;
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
    const ElementSearch root_search = find_element(xml, "xliff", 0U);
    if (root_search.unclosed) {
        return make_error(ErrorCode::InvalidArgument, "unclosed <xliff> root element");
    }
    if (!root_search.element) {
        return make_error(ErrorCode::InvalidArgument, "missing <xliff> root element");
    }
    const XmlElement& root = *root_search.element;
    const std::string version = find_attr(root.attrs, "version");
    const bool is_v2 = version.starts_with("2.");
    const std::string root_trg = find_attr(root.attrs, "trgLang");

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
    while (true) {
        const ElementSearch file_search = find_element(root.body, "file", file_pos);
        if (file_search.unclosed) {
            out.problems.push_back({line_at(xml, root.body_pos + file_search.unclosed_pos),
                                    "unclosed <file> element"});
            break;
        }
        if (!file_search.element) {
            break;
        }
        const XmlElement& file_el = *file_search.element;
        file_pos = file_el.end_pos;
        const std::size_t file_body_abs = root.body_pos + file_el.body_pos;
        const std::string target_lang =
            is_v2 ? root_trg : find_attr(file_el.attrs, "target-language");
        const std::string source_lang =
            is_v2 ? find_attr(root.attrs, "srcLang") : find_attr(file_el.attrs, "source-language");
        const std::string active_locale = !target_lang.empty() ? target_lang : source_lang;
        Translation& tr = get_translation(active_locale);

        if (is_v2) {
            std::size_t unit_pos = 0;
            while (true) {
                const ElementSearch unit_search = find_element(file_el.body, "unit", unit_pos);
                if (unit_search.unclosed) {
                    out.problems.push_back({line_at(xml, file_body_abs + unit_search.unclosed_pos),
                                            "unclosed XLIFF 2.0 <unit> element"});
                    break;
                }
                if (!unit_search.element) {
                    break;
                }
                const XmlElement& unit = *unit_search.element;
                unit_pos = unit.end_pos;
                const std::size_t unit_body_abs = file_body_abs + unit.body_pos;
                std::string context = find_attr(unit.attrs, "name");
                if (context.empty()) {
                    context = find_attr(unit.attrs, "type");
                }
                std::map<std::string, std::vector<std::string>, std::less<>> unit_forms;
                std::size_t seg_pos = 0;
                while (true) {
                    const ElementSearch seg_search = find_element(unit.body, "segment", seg_pos);
                    if (seg_search.unclosed) {
                        out.problems.push_back(
                            {line_at(xml, unit_body_abs + seg_search.unclosed_pos),
                             "unclosed XLIFF 2.0 <segment> element"});
                        break;
                    }
                    if (!seg_search.element) {
                        break;
                    }
                    const XmlElement& seg = *seg_search.element;
                    seg_pos = seg.end_pos;
                    const std::size_t seg_open_abs = unit_body_abs + seg.open_pos;
                    const std::size_t seg_body_abs = unit_body_abs + seg.body_pos;
                    const ElementSearch src = find_element(seg.body, "source", 0U);
                    const ElementSearch trg = find_element(seg.body, "target", 0U);
                    if (src.unclosed) {
                        out.problems.push_back({line_at(xml, seg_body_abs + src.unclosed_pos),
                                                "unclosed <source> element"});
                        continue;
                    }
                    if (trg.unclosed) {
                        out.problems.push_back({line_at(xml, seg_body_abs + trg.unclosed_pos),
                                                "unclosed <target> element"});
                        continue;
                    }
                    if (!src.element) {
                        out.problems.push_back(
                            {line_at(xml, seg_open_abs), "XLIFF 2.0 <segment> missing <source>"});
                        continue;
                    }
                    bool src_malformed = false;
                    bool trg_malformed = false;
                    const std::string source_text =
                        strip_inline_tags(src.element->body, &src_malformed);
                    const std::string target_text =
                        trg.element ? strip_inline_tags(trg.element->body, &trg_malformed)
                                    : std::string();
                    if (src_malformed || trg_malformed) {
                        out.problems.push_back({line_at(xml, seg_open_abs),
                                                "malformed inline markup in XLIFF segment"});
                    }
                    if (!source_text.empty() && !target_text.empty()) {
                        unit_forms[source_text].push_back(target_text);
                    }
                }
                for (auto& [source_text, forms] : unit_forms) {
                    if (forms.size() == 1U) {
                        tr.add_message(source_text, forms.front(), context);
                    } else if (forms.size() > 1U) {
                        tr.add_plural_message(source_text, std::move(forms), context);
                    }
                }
            }
        } else {
            std::map<std::pair<std::string, std::string>,
                     std::vector<std::pair<std::size_t, std::string>>>
                plural_buckets;
            std::size_t tu_pos = 0;
            while (true) {
                const ElementSearch tu_search = find_element(file_el.body, "trans-unit", tu_pos);
                if (tu_search.unclosed) {
                    out.problems.push_back({line_at(xml, file_body_abs + tu_search.unclosed_pos),
                                            "unclosed XLIFF 1.2 <trans-unit> element"});
                    break;
                }
                if (!tu_search.element) {
                    break;
                }
                const XmlElement& tu = *tu_search.element;
                tu_pos = tu.end_pos;
                const std::size_t tu_open_abs = file_body_abs + tu.open_pos;
                const std::size_t tu_body_abs = file_body_abs + tu.body_pos;
                const std::string context = find_attr(tu.attrs, "resname");
                const std::string plural_idx_str = find_attr(tu.attrs, "x-plural-index");
                const ElementSearch src = find_element(tu.body, "source", 0U);
                const ElementSearch trg = find_element(tu.body, "target", 0U);
                if (src.unclosed) {
                    out.problems.push_back({line_at(xml, tu_body_abs + src.unclosed_pos),
                                            "unclosed <source> element"});
                    continue;
                }
                if (trg.unclosed) {
                    out.problems.push_back({line_at(xml, tu_body_abs + trg.unclosed_pos),
                                            "unclosed <target> element"});
                    continue;
                }
                if (!src.element) {
                    out.problems.push_back(
                        {line_at(xml, tu_open_abs), "XLIFF 1.2 <trans-unit> missing <source>"});
                    continue;
                }
                bool src_malformed = false;
                bool trg_malformed = false;
                const std::string source_text =
                    strip_inline_tags(src.element->body, &src_malformed);
                const std::string target_text =
                    trg.element ? strip_inline_tags(trg.element->body, &trg_malformed)
                                : std::string();
                if (src_malformed || trg_malformed) {
                    out.problems.push_back(
                        {line_at(xml, tu_open_abs), "malformed inline markup in XLIFF trans-unit"});
                }
                if (!source_text.empty() && !target_text.empty()) {
                    std::size_t plural_idx = 0U;
                    if (!plural_idx_str.empty()) {
                        const auto parsed_idx = std::from_chars(
                            plural_idx_str.data(), plural_idx_str.data() + plural_idx_str.size(),
                            plural_idx);
                        if (parsed_idx.ec == std::errc{} &&
                            parsed_idx.ptr == plural_idx_str.data() + plural_idx_str.size()) {
                            plural_buckets[{context, source_text}].emplace_back(plural_idx,
                                                                                target_text);
                            continue;
                        }
                    }
                    tr.add_message(source_text, target_text, context);
                }
            }
            for (auto& [key, indexed] : plural_buckets) {
                std::ranges::sort(indexed,
                                  [](const auto& a, const auto& b) { return a.first < b.first; });
                std::vector<std::string> forms;
                forms.reserve(indexed.size());
                for (auto& [idx, form] : indexed) {
                    (void)idx;
                    forms.push_back(std::move(form));
                }
                tr.add_plural_message(key.second, std::move(forms), key.first);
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
        if (forms.size() == 1U) {
            out.append("      <trans-unit id=\"" + std::to_string(id++) + "\"");
            if (!key.first.empty()) {
                out.append(" resname=\"" + xml_escape(key.first) + "\"");
            }
            out.append(">\n");
            out.append("        <source>" + xml_escape(key.second) + "</source>\n");
            out.append("        <target>" + xml_escape(forms.front()) + "</target>\n");
            out.append("      </trans-unit>\n");
        } else {
            const std::size_t group_id = id++;
            for (std::size_t f = 0; f < forms.size(); ++f) {
                out.append("      <trans-unit id=\"" + std::to_string(group_id) + "[" +
                           std::to_string(f) + "]\" x-plural-index=\"" + std::to_string(f) + "\"");
                if (!key.first.empty()) {
                    out.append(" resname=\"" + xml_escape(key.first) + "\"");
                }
                out.append(">\n");
                out.append("        <source>" + xml_escape(key.second) + "</source>\n");
                out.append("        <target>" + xml_escape(forms[f]) + "</target>\n");
                out.append("      </trans-unit>\n");
            }
        }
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
        for (std::size_t f = 0; f < forms.size(); ++f) {
            if (forms.size() == 1U) {
                out.append("      <segment>\n");
            } else {
                out.append("      <segment id=\"" + std::to_string(f) + "\">\n");
            }
            out.append("        <source>" + xml_escape(key.second) + "</source>\n");
            out.append("        <target>" + xml_escape(forms[f]) + "</target>\n");
            out.append("      </segment>\n");
        }
        out.append("    </unit>\n");
    }
    out.append("  </file>\n");
    out.append("</xliff>\n");
    return out;
}

}
