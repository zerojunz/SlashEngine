#pragma once

#include "slash/core/result.hpp"
#include "slash/l10n/translation.hpp"

#include <string>
#include <string_view>

namespace slash::l10n {

[[nodiscard]] Result<TranslationFile> read_xliff(std::string_view xml);

[[nodiscard]] std::string write_xliff_12(const Translation& translation,
                                         std::string_view source_locale = "en",
                                         std::string_view original = "messages");

[[nodiscard]] std::string write_xliff_20(const Translation& translation,
                                         std::string_view source_locale = "en",
                                         std::string_view file_id = "messages");

}
