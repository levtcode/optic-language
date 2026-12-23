/** @file terminal.hpp
 * @brief Shared terminal presentation for the coordinator and compiler.
 */
#pragma once

#include <cstdio>
#include <initializer_list>
#include <iosfwd>
#include <string>
#include <string_view>

namespace optic::terminal {
enum class Tool { Toolchain, Compiler };

enum Color {
    plain = 0, dim = 90, operation = 91, literal = 92, name = 93,
    type = 94, declaration = 95, accent = 96,
    failure = operation, success = literal, warning = name
};

bool use_color(std::string_view mode, std::FILE* stream);
std::string repeat(std::string_view glyph, std::size_t count);
std::string quantity(std::size_t count, std::string_view unit);
std::string display_path(const std::string& path);
std::size_t display_width(std::string_view text);

// Only presentation symbols change. Never replace characters in paths or source text.
struct Symbols {
    const char *heavy, *light, *vertical, *cross;
    const char *top_left, *top_right, *bottom_left, *bottom_right;
    const char *major, *minor, *separator, *arrow, *empty;
    const char *branch, *last, *guide;
    const char *ok, *error, *alert, *on, *off;
};

struct Style {
    bool color = false;
    std::size_t width = 80;
    bool unicode = true;
    bool interactive = false;

    const Symbols& symbols() const;
    std::string paint(int tone, std::string_view text) const;
    std::string wrap(std::string_view text, std::size_t hanging = 0) const;
    std::string metrics(std::initializer_list<std::string> values) const;
    std::string table_rule(std::initializer_list<std::size_t> widths) const;
    std::string section(std::string_view title, std::string_view short_title = {},
                        std::string_view compact = {}) const;
    std::string subsection(std::string_view title = {}) const;
    void banner(std::ostream& out, Tool tool, std::string_view mode, const char* argv0) const;
    void help_entry(std::ostream& out, std::string_view label, std::string_view description) const;
};

Style stdout_style(std::string_view mode = "auto");
} // namespace optic::terminal
