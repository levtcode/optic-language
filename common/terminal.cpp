/** @file terminal.cpp
 * @brief Width-aware Unicode headings and optional ANSI colors.
 */
#include "common/terminal.hpp"
#include "common/executable.hpp"
#include "common/text.hpp"

#include <algorithm>
#include <filesystem>
#include <format>
#include <ostream>

#ifdef _WIN32
#define NOMINMAX
#include <io.h>
#include <windows.h>
#else
#include <sys/ioctl.h>
#include <unistd.h>
#endif

namespace optic::terminal {
bool use_color(std::string_view mode, std::FILE* stream) {
#ifdef _WIN32
    const bool interactive = _isatty(_fileno(stream));
#else
    const bool interactive = isatty(fileno(stream));
#endif
    return mode == "enable" || (mode == "auto" && interactive);
}

Style stdout_style(std::string_view mode) {
    std::size_t columns = 0;
#ifdef _WIN32
    CONSOLE_SCREEN_BUFFER_INFO info{};
    if (GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &info)) {
        columns = info.srWindow.Right - info.srWindow.Left + 1;
    }
#else
    winsize size{};
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) == 0) {
        columns = size.ws_col;
    }
#endif
    return {use_color(mode, stdout), columns ? std::min<std::size_t>(columns, 100) : 80};
}

std::string repeat(std::string_view glyph, std::size_t count) {
    std::string line;
    line.reserve(glyph.size() * count);
    for (std::size_t i = 0; i < count; ++i) {
        line += glyph;
    }
    return line;
}

std::string quantity(std::size_t count, std::string_view unit) {
    return std::format("{} {}{}", count, unit, count == 1 ? "" : "s");
}

std::string display_path(const std::string& filename) {
    const std::filesystem::path path(filename);
    std::error_code error;
    if (path.is_absolute()) {
        const auto cwd = std::filesystem::current_path(error);
        if (!error) {
            const auto relative = path.lexically_relative(cwd);
            if (!relative.empty()) {
                return text::escape_path(relative.generic_string());
            }
        }
    }
    return text::escape_path(path.generic_string());
}

std::string Style::paint(int tone, std::string_view text) const {
    if (!color || tone == plain || text.empty()) {
        return std::string(text);
    }
    return std::format("\033[{}m{}\033[0m", tone, text);
}

std::string Style::table_rule(std::initializer_list<std::size_t> widths) const {
    std::string rule;
    for (const auto columns : widths) {
        if (!rule.empty()) {
            rule += "─┼─";
        }
        rule += repeat("─", columns);
    }
    return paint(dim, rule);
}

std::string Style::section(std::string_view title) const {
    // All section titles are ASCII. Count cells before adding ANSI and UTF-8 rules.
    if (width < title.size() + 3) {
        return "\n" + paint(accent, title) + "\n\n";
    }
    const auto used = title.size() + 4;
    const auto rule = width > used ? " " + paint(dim, repeat("━", width - used)) : "";
    return "\n" + paint(accent, "━━ " + std::string(title)) + rule + "\n\n";
}

std::string Style::subsection(std::string_view title) const {
    return "  " + paint(accent, "◇ " + std::string(title));
}

void Style::banner(std::ostream& out, Tool tool, std::string_view mode, const char* argv0) const {
    constexpr std::string_view version = "v" OPTIC_VERSION;
    const bool compiler = tool == Tool::Compiler;
    const std::string_view title = compiler ? "Optic Compiler" : "Optic Toolchain";
    const std::string_view command = compiler ? "opticc" : "optic";
    const auto heading = paint(accent, std::format("◆ {}", title));
    const auto subtitle = paint(dim, std::format("{} · {}", command, mode));
    const auto occupied = title.size() + version.size() + 8; // diamond, borders and padding
    const auto second = command.size() + mode.size() + 7;
    if (width <= occupied || width < second) {
        out << heading << '\n' << subtitle << " " << version << '\n';
    } else {
        const auto rule = repeat("─", width - 2);
        const auto side = paint(dim, "│");
        out << paint(dim, "╭" + rule + "╮") << '\n'
            << side << "  " << heading << std::string(width - occupied, ' ')
            << paint(accent, version) << "  " << side << '\n'
            << side << "  " << subtitle << std::string(width - second, ' ') << side << '\n'
            << paint(dim, "╰" + rule + "╯") << '\n';
    }

    const auto path = executable_path(argv0).generic_u8string();
    const std::string_view bytes(reinterpret_cast<const char*>(path.data()), path.size());
    out << paint(dim, "  Executable  ")
        << paint(name, bytes.empty() ? "unavailable" : text::escape_path(bytes)) << '\n';
}

void Style::help_entry(std::ostream& out, std::string_view label,
                       std::string_view description) const {
    // Help labels and prose are ASCII. Apply color after measuring the columns.
    constexpr std::size_t column = 22;
    const bool stacked = width < 60 || label.size() + 4 > column;
    const auto indent = stacked ? 4u : column;
    out << "  " << paint(name, label);
    if (stacked) {
        out << '\n' << std::string(indent, ' ');
    } else {
        out << std::string(column - label.size() - 2, ' ');
    }
    const auto available = width > indent ? width - indent : 1;
    while (description.size() > available) {
        auto split = description.rfind(' ', available);
        if (split == description.npos) {
            split = description.find(' ');
        }
        if (split == description.npos) {
            break;
        }
        out << description.substr(0, split) << '\n' << std::string(indent, ' ');
        description.remove_prefix(split + 1);
    }
    out << description << '\n';
}
} // namespace optic::terminal
