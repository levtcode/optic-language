/** @file text.cpp
 * @brief Validate Unicode scalars and escape control bytes for display.
 */
#include "common/text.hpp"

namespace optic::text {
bool is_scalar_character(std::string_view value) {
    if (value.empty()) {
        return false;
    }

    const auto lead = static_cast<unsigned char>(value[0]);
    unsigned count = 1, code = lead;

    if (lead >= 0xc2 && lead <= 0xdf) {
        count = 2;
        code = lead & 0x1f;
    } else if (lead >= 0xe0 && lead <= 0xef) {
        count = 3;
        code = lead & 0x0f;
    } else if (lead >= 0xf0 && lead <= 0xf4) {
        count = 4;
        code = lead & 0x07;
    } else if (lead >= 0x80) {
        return false;
    }

    if (value.size() != count) {
        return false;
    }

    for (unsigned i = 1; i < count; ++i) {
        const auto c = static_cast<unsigned char>(value[i]);

        if ((c & 0xc0) != 0x80) {
            return false;
        }
        code = (code << 6) | (c & 0x3f);
    }

    if ((count == 2 && code < 0x80) || (count == 3 && code < 0x800) ||
        (count == 4 && code < 0x10000)) {
        return false;
    }

    return code <= 0x10ffff && !(code >= 0xd800 && code <= 0xdfff);
}

namespace {
std::string escape(std::string_view value, bool quoted) {
    constexpr std::string_view hex_digits = "0123456789abcdef";
    std::string escaped;

    for (std::size_t i = 0; i < value.size(); ++i) {
        const unsigned char character = value[i];
        // Byte escapes such as \xFF can decode to invalid UTF-8. Keep dumps
        // readable and valid in Unicode terminals and serialized documents.
        if (character >= 128) {
            const unsigned length = character < 0xe0 ? 2 : character < 0xf0 ? 3 : 4;
            const auto scalar = value.substr(i, length);
            if (is_scalar_character(scalar)) {
                escaped += scalar;
                i += length - 1;
                continue;
            }
        }
        switch (character) {
            case '\\':
                escaped += quoted ? "\\\\" : "\\";
                break;
            case '"':
                escaped += quoted ? "\\\"" : "\"";
                break;
            case '\n':
                escaped += "\\n";
                break;
            case '\r':
                escaped += "\\r";
                break;
            case '\t':
                escaped += "\\t";
                break;
            case '\a':
                escaped += "\\a";
                break;
            case '\b':
                escaped += "\\b";
                break;
            case '\f':
                escaped += "\\f";
                break;
            case '\v':
                escaped += "\\v";
                break;
            default:
                if (character < 0x20 || character >= 0x7f) {
                    escaped += "\\x";
                    escaped += hex_digits[character >> 4];
                    escaped += hex_digits[character & 0x0f];
                } else {
                    escaped += static_cast<char>(character);
                }
        }
    }

    return escaped;
}
} // namespace

std::string escape_text(std::string_view value) {
    return escape(value, true);
}

std::string escape_path(std::string_view value) {
    return escape(value, false);
}
} // namespace optic::text
