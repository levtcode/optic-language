/**
 * @file args.cpp
 * @brief Compiler argument inspection and typed option parsing.
 *
 * C++ declarations and definitions belong to namespace optic::compiler::driver.
 */

#include "compiler/driver/args.hpp"
#include "common/text.hpp"

#include <algorithm>
#include <charconv>
#include <format>
#include <iostream>
#include <map>
#include <sstream>

namespace optic::compiler::driver {

namespace {
constexpr std::size_t minimum_name_width = 20;

std::string option_value(const ArgValue& value) {
    std::ostringstream out;
    std::visit(
        [&out](const auto& item) {
            using T = std::decay_t<decltype(item)>;

            if constexpr (std::is_same_v<T, bool>) {
                out << (item ? "true" : "false");
            } else {
                out << item;
            }
        },
        value);
    return out.str();
}

void print_settings(terminal::Style style, std::string_view heading,
                    std::string_view value_heading, std::size_t value_width,
                    const std::map<std::string, std::string>& settings) {
    auto width = style.width >= 40 ? minimum_name_width : std::size_t{4};
    for (const auto& [name, value] : settings) {
        width = std::max(width, terminal::display_width(name));
        value_width = std::max(value_width, terminal::display_width(value));
    }

    std::cout << '\n' << style.subsection(heading) << '\n';
    if (width + value_width + 7 > style.width) {
        for (const auto& [name, value] : settings) {
            std::cout << style.wrap(name) << '\n' << style.wrap("  " + value) << '\n';
        }
        return;
    }
    const auto bar = style.paint(terminal::dim, std::format(" {} ", style.symbols().vertical));
    std::cout << "    "
              << style.paint(terminal::accent, std::format("{:<{}}", "Name", width)) << bar
              << style.paint(terminal::accent, value_heading) << "\n    "
              << style.table_rule({width, value_width}) << '\n';
    for (const auto& [name, value] : settings) {
        std::cout << "    " << std::format("{:<{}}", name, width) << bar << value << '\n';
    }
}
} // namespace

void print_args(const CompilerConfig& config) {
    const auto style = config.debug_style;
    const auto& g = style.symbols();
    const auto& files = config.input_files;
    const auto inputs = style.width < 21 ? "Files" : "Input files";
    std::cout << style.section("Compiler Configuration", "Configuration", "Config")
              << style.subsection(std::format("{} ({})", inputs, files.size())) << '\n';
    for (std::size_t i = 0; i < files.size(); ++i) {
        const auto prefix = style.paint(terminal::dim, i + 1 == files.size() ? g.last : g.branch);
        std::cout << style.wrap("    " + prefix + style.paint(terminal::name, text::escape_path(files[i])), 4)
                  << '\n';
    }

    std::map<std::string, std::string> options, flags;
    for (const auto& [name, value] : config.options) {
        options.emplace(name, style.paint(terminal::declaration, option_value(value)));
    }
    for (const auto& [name, enabled] : config.flags) {
        flags.emplace(name, enabled ? style.paint(terminal::success, std::format("{} enabled", g.on))
                                    : style.paint(terminal::dim, std::format("{} disabled", g.off)));
    }
    print_settings(style, "Options", "Value", 7, options);
    print_settings(style, "Flags", "State", 10, flags);
}

int match_compiler_arg(const std::string_view& arg, size_t* index) {
    if (arg.empty() || arg[0] != '-') {
        return -1;
    }

    size_t i = 0;

    while (i < arg.size() && arg[i] != '=') {
        i++;
    }

    *index = i;

    if (i++ != arg.size()) {
        return 1;
    } else {
        return 0;
    }
}

bool same_arg_type(const ArgValue& a, const ArgValue& b) {
    return std::visit(
        []<typename A, typename B>(const A&, const B&) { return std::is_same_v<A, B>; }, a, b);
}

ArgValue parse_value(const std::string_view& option_name, size_t* index) {
    if (*index >= option_name.size()) {
        *index = std::string::npos;
        return std::string{};
    }

    std::string_view value = option_name.substr(*index + 1);

    if (value.empty()) {
        *index = std::string::npos;
        return std::string{};
    }

    if (value == "true") {
        return true;
    }

    if (value == "false") {
        return false;
    }

    int integer_value{};

    auto [int_ptr, int_ec] =
        std::from_chars(value.data(), value.data() + value.size(), integer_value);

    if (int_ec == std::errc{} && int_ptr == value.data() + value.size()) {
        return integer_value;
    }

    double floating_value{};
    const auto [float_ptr, float_ec] =
        std::from_chars(value.data(), value.data() + value.size(), floating_value);

    if (float_ec == std::errc{} && float_ptr == value.data() + value.size()) {
        return floating_value;
    }

    return std::string{value};
}

} // namespace optic::compiler::driver
