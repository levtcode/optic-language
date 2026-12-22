/** @file text.hpp
 * @brief UTF-8 validation and single-line escaping for toolchain output.
 */
#pragma once

#include <string>
#include <string_view>

namespace optic::text {
bool is_scalar_character(std::string_view value);
std::string escape_text(std::string_view value);
/// Keep quotes and backslashes literal in unquoted paths, escaping control bytes.
std::string escape_path(std::string_view value);
} // namespace optic::text
