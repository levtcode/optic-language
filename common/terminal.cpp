/** @file terminal.cpp
 * @brief Width-aware Unicode headings and optional ANSI colors.
 */
#include "common/terminal.hpp"
#include "common/executable.hpp"
#include "common/text.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <ostream>

#ifdef _WIN32
#define NOMINMAX
#include <io.h>
#include <windows.h>
#else
#include <langinfo.h>
#include <locale.h>
#include <sys/ioctl.h>
#include <unistd.h>
#ifdef __APPLE__
#include <xlocale.h>
#endif
#endif

namespace optic::terminal {
namespace {
bool is_terminal(std::FILE* stream) {
#ifdef _WIN32
    return _isatty(_fileno(stream));
#else
    return isatty(fileno(stream));
#endif
}

bool dumb_terminal() {
    const auto* term = std::getenv("TERM");
    return term && std::string_view(term) == "dumb";
}

bool supports_unicode() {
    if (dumb_terminal()) {
        return false;
    }
#ifdef _WIN32
    return !is_terminal(stdout) || GetConsoleOutputCP() == CP_UTF8;
#else
    // Read LC_ALL / LC_CTYPE / LANG without changing the compiler's process locale.
    const auto locale = newlocale(LC_CTYPE_MASK, "", nullptr);
    if (!locale) {
        return false;
    }
    const auto* codeset = nl_langinfo_l(CODESET, locale);
    const std::string_view charset = codeset ? codeset : "";
    const bool utf8 = charset == "UTF-8" || charset == "UTF8" ||
                      charset == "utf-8" || charset == "utf8";
    freelocale(locale);
    return utf8;
#endif
}

// C++23 string formatting measures grapheme clusters in estimated display cells.
// Padding to the UTF-8 byte length gives the difference between bytes and cells.
std::size_t cells(std::string_view text) {
    if (text.empty() || std::all_of(text.begin(), text.end(), [](unsigned char c) { return c < 128; })) {
        return text.size();
    }
    const auto padded = std::formatted_size("{:<{}}", text, text.size());
    return text.size() - (padded - text.size());
}

// Take one SGR escape or a run of printable text. Style::paint only emits SGR.
std::string_view next_run(std::string_view& text) {
    std::size_t length = text.find('\033');
    if (length == 0) {
        const auto end = text.find('m');
        length = end == text.npos ? 1 : end + 1;
    } else if (length == text.npos) {
        length = text.size();
    }
    const auto run = text.substr(0, length);
    text.remove_prefix(length);
    return run;
}
} // namespace

std::size_t display_width(std::string_view text) {
    std::size_t width = 0;
    while (!text.empty()) {
        const auto run = next_run(text);
        if (run.front() != '\033') {
            width += cells(run);
        }
    }
    return width;
}

bool use_color(std::string_view mode, std::FILE* stream) {
    const auto* no_color = std::getenv("NO_COLOR");
    if (mode != "auto") {
        return mode == "enable";
    }
    if (!is_terminal(stream) || dumb_terminal() || (no_color && *no_color)) {
        return false;
    }
#ifdef _WIN32
    DWORD flags = 0;
    const auto handle = reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(stream)));
    return GetConsoleMode(handle, &flags) && (flags & ENABLE_VIRTUAL_TERMINAL_PROCESSING);
#else
    return true;
#endif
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
    return {use_color(mode, stdout), columns ? std::min<std::size_t>(columns, 100) : 80,
            supports_unicode(), is_terminal(stdout)};
}

const Symbols& Style::symbols() const {
    static constexpr Symbols utf8{
        "━", "─", "│", "┼", "╭", "╮", "╰", "╯",
        "◆", "◇", " · ", "→", "—", "├── ", "└── ", "│   ",
        "✓", "✗", "▲", "●", "○"};
    static constexpr Symbols ascii{
        "=", "-", "|", "+", "+", "+", "+", "+",
        "*", ">", " - ", "->", "-", "|-- ", "\\-- ", "|   ",
        "[OK]", "[FAIL]", "[!]", "[x]", "[ ]"};
    static constexpr auto narrow_utf8 = [] {
        auto g = utf8;
        g.branch = "├ ";
        g.last = "└ ";
        g.guide = "│ ";
        return g;
    }();
    static constexpr auto narrow_ascii = [] {
        auto g = ascii;
        g.branch = "| ";
        g.last = "\\ ";
        g.guide = "| ";
        return g;
    }();
    if (width < 48) {
        return unicode ? narrow_utf8 : narrow_ascii;
    }
    return unicode ? utf8 : ascii;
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

std::string Style::wrap(std::string_view text, std::size_t hanging) const {
    if (!interactive || !width || text.size() <= width) {
        return std::string(text);
    }
    // Choose the same breaks with or without color. Keep SGR sequences intact
    // when copying each group of visible bytes back to the output.
    std::string visible;
    auto remaining = text;
    while (!remaining.empty()) {
        const auto run = next_run(remaining);
        if (run.front() != '\033') {
            visible += run;
        }
    }
    std::string_view plain = visible;
    std::string result;
    hanging = std::min(hanging, width / 2);
    auto room = width;
    while (plain.size() > room) {
        // C++23 string precision stops on a grapheme boundary.
        auto part = std::format("{:.{}}", plain, room);
        if (part.size() == plain.size()) {
            break;
        }
        if (part.empty()) {
            // A two-cell glyph cannot fit in a one-column terminal.
            part = std::format("{:.2}", plain);
        }
        auto count = part.size();
        const auto split = part.find_last_of(" /-");
        if (split != part.npos && split > 0 && part.find_first_not_of(' ') < split &&
            count < plain.size() && plain[count] != ' ' &&
            static_cast<unsigned char>(plain[split + 1]) < 128) {
            count = split + 1;
        }
        plain.remove_prefix(count);
        while (count) {
            if (text.front() == '\033') {
                result += next_run(text);
                continue;
            }
            const auto length = std::min(count, text.substr(0, count).find('\033'));
            result += text.substr(0, length);
            text.remove_prefix(length);
            count -= length;
        }
        if (!plain.empty()) {
            result += '\n';
            result.append(hanging, ' ');
            room = width - hanging;
        }
    }
    result += text;
    return result;
}

std::string Style::metrics(std::initializer_list<std::string> values) const {
    // Keep related counts in pairs when all four do not fit on one line.
    std::string result, row;
    const auto gap = display_width(symbols().separator);
    std::size_t total = 2;
    for (const auto& value : values) {
        total += display_width(value);
    }
    if (values.size() > 1) {
        total += gap * (values.size() - 1);
    }
    std::size_t index = 0;
    for (const auto& value : values) {
        const bool pair_break = total > width && index == 2;
        if (!row.empty() && (pair_break || display_width(row) + gap + display_width(value) > width)) {
            result += wrap(row) + "\n";
            row.clear();
        }
        row += row.empty() ? "  " : symbols().separator;
        row += value;
        ++index;
    }
    return result + wrap(row);
}

std::string Style::table_rule(std::initializer_list<std::size_t> widths) const {
    const auto& g = symbols();
    std::string rule;
    for (const auto columns : widths) {
        if (!rule.empty()) {
            rule += g.light;
            rule += g.cross;
            rule += g.light;
        }
        rule += repeat(g.light, columns);
    }
    return paint(dim, rule);
}

std::string Style::section(std::string_view title, std::string_view short_title,
                           std::string_view compact) const {
    for (auto alternative : {short_title, compact}) {
        if (display_width(title) + 7 > width && !alternative.empty()) {
            title = alternative;
        }
    }
    const auto heavy = symbols().heavy;
    auto heading = std::string(title);
    if (display_width(title) + 3 <= width) {
        heading = repeat(heavy, 2) + " " + heading;
    }
    const auto used = display_width(heading) + 1;
    const auto rule = width > used ? " " + paint(dim, repeat(heavy, width - used)) : "";
    return "\n" + wrap(paint(accent, heading) + rule) + "\n\n";
}

std::string Style::subsection(std::string_view title) const {
    return wrap("  " + paint(accent, std::format("{} {}", symbols().minor, title)), 4);
}

void Style::banner(std::ostream& out, Tool tool, std::string_view mode, const char* argv0) const {
    constexpr std::string_view version = "v" OPTIC_VERSION;
    const auto& g = symbols();
    const bool compiler = tool == Tool::Compiler;
    const auto title = compiler ? "Optic Compiler" : "Optic Toolchain";
    const auto command = compiler ? "opticc" : "optic";
    const auto heading = paint(accent, std::format("{} {}", g.major, title));
    const auto subtitle = paint(dim, std::format("{}{}{}", command, g.separator, mode));
    const auto release = paint(accent, version);
    const auto occupied = display_width(heading) + display_width(version) + 6;
    if (width >= std::max(display_width(heading), display_width(subtitle)) + 6) {
        const auto rule = repeat(g.light, width - 2);
        const auto side = paint(dim, g.vertical);
        auto row = [&](const std::string& content) {
            out << side << "  " << content
                << std::string(width - 4 - display_width(content), ' ') << side << '\n';
        };
        out << paint(dim, g.top_left + rule + g.top_right) << '\n';
        if (width > occupied) {
            row(heading + std::string(width - occupied, ' ') + release);
        } else {
            row(heading);
        }
        row(subtitle);
        if (width <= occupied) {
            row(release);
        }
        out << paint(dim, g.bottom_left + rule + g.bottom_right) << '\n';
    } else {
        out << wrap(display_width(heading) <= width ? heading : paint(accent, title)) << '\n'
            << wrap(subtitle) << '\n' << wrap(release) << '\n';
    }

    const auto path = executable_path(argv0).generic_u8string();
    const std::string_view bytes(reinterpret_cast<const char*>(path.data()), path.size());
    const auto filename = paint(name, bytes.empty() ? "unavailable" : text::escape_path(bytes));
    constexpr std::string_view path_label = "  Executable";
    if (interactive && path_label.size() + 2 + display_width(filename) > width) {
        out << wrap(paint(dim, path_label)) << '\n' << wrap(filename) << '\n';
    } else {
        out << paint(dim, path_label) << "  " << filename << '\n';
    }
}

void Style::help_entry(std::ostream& out, std::string_view label,
                       std::string_view description) const {
    constexpr std::size_t column = 22;
    const auto used = display_width(label) + 2;
    const auto heading = "  " + paint(name, label);
    if (width < 60 || used + 2 > column) {
        out << wrap(heading, 2) << '\n' << wrap("    " + std::string(description), 4) << '\n';
    } else {
        out << wrap(heading + std::string(column - used, ' ') + std::string(description), column) << '\n';
    }
}
} // namespace optic::terminal
