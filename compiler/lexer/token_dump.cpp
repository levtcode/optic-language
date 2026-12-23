/** @file token_dump.cpp
 * @brief Compact per-module token inspection with single-line escaped values.
 */
#include "compiler/lexer/lexer.hpp"

#include <algorithm>
#include <format>
#include <iostream>
#include <string_view>

namespace optic::compiler::lexer {
namespace {
terminal::Color token_color(TokenType kind) {
    using enum TokenType;
    switch (kind) {
        case Identifier:
            return terminal::name;
        case IntegerLiteral: case FloatLiteral: case StringLiteral: case CharLiteral:
        case LiteralTrue: case LiteralFalse: case Null: case FString: case RawString:
            return terminal::literal;
        case Int: case Float: case Bool: case String: case Char: case Pointer:
        case Array: case Tuple: case Dict: case Double: case Void: case Unsigned:
        case Long: case Short: case Vector:
            return terminal::type;
        case Newline:
            return terminal::dim;
        case EndOfFile:
            return terminal::accent;
        case LeftParen: case RightParen: case LeftBrace: case RightBrace:
        case LeftBracket: case RightBracket: case Colon: case Semicolon: case Comma:
        case Point: case Scope: case Arrow:
            return terminal::plain;
        default:
            // Operators form one contiguous group in tokens_types.def.
            if (kind == TernaryOp || (kind >= Equal && kind <= GreaterEqual)) {
                return terminal::operation;
            }
            return terminal::declaration;
    }
}

std::string position(const token_t& token) {
    return std::to_string(token.line) + ":" + std::to_string(token.column);
}

std::string representation(const token_t& token, const terminal::Symbols& g) {
    if (token.type == TokenType::EndOfFile) {
        return g.empty;
    }

    if (token.type == TokenType::Newline) {
        return "\"\\n\"";
    }

    return "\"" + escape_text(token.value) + "\"";
}
} // namespace

void Lexer::print_tokens(const driver::Module& source) {
    print_tokens(source, std::cout);
}

void Lexer::print_tokens(const driver::Module& source, std::ostream& out,
                         terminal::Style style, driver::ModuleID id) {
    constexpr std::string_view position_header = "Line:Col";
    constexpr std::string_view type_header = "Type";
    std::size_t position_width = position_header.size();
    std::size_t type_width = type_header.size();

    for (const auto& token : source.get_tokens()) {
        position_width = std::max(position_width, position(token).size());
        type_width = std::max(type_width, std::string_view(to_string_token(token.type)).size());
    }

    const auto& g = style.symbols();
    const auto title = style.subsection() + source.display_name(style, id);
    const auto count = terminal::quantity(source.token_count(), "token");
    out << style.wrap(title, 2);
    if (terminal::display_width(title) + 3 + count.size() <= style.width) {
        out << style.paint(terminal::dim, g.separator + count);
    } else {
        out << '\n' << style.wrap("    " + style.paint(terminal::dim, count));
    }
    out << "\n\n";

    const auto bar = style.paint(terminal::dim, std::format(" {} ", g.vertical));
    const auto fixed = position_width + type_width + 8;
    const std::string_view value_header = fixed + 14 <= style.width ? "Representation" : "Value";
    const bool stacked = fixed + value_header.size() > style.width;
    if (stacked) {
        const auto labels = style.width < 23 ? "Pos Type Value" : "Line:Col / Type / Value";
        out << style.wrap(style.paint(terminal::accent, labels)) << '\n'
            << style.table_rule({style.width}) << '\n';
    } else {
        out << "  " << style.paint(terminal::accent, std::format("{:>{}}", position_header, position_width))
            << bar << style.paint(terminal::accent, std::format("{:<{}}", type_header, type_width))
            << bar << style.paint(terminal::accent, value_header) << "\n  "
            << style.table_rule({position_width, type_width, value_header.size()}) << '\n';
    }
    for (const auto& token : source.get_tokens()) {
        const auto tone = token_color(token.type);
        const auto location = position(token);
        const auto kind = to_string_token(token.type);
        const auto value = style.paint(tone, representation(token, g));
        if (stacked) {
            out << style.wrap(style.paint(terminal::dim, location) + " " + style.paint(tone, kind), 2)
                << '\n' << style.wrap("  " + value, 2) << '\n';
        } else {
            const auto row = "  " + style.paint(terminal::dim, std::format("{:>{}}", location, position_width))
                           + bar + style.paint(tone, std::format("{:<{}}", kind, type_width)) + bar;
            if (style.interactive && fixed + terminal::display_width(value) > style.width) {
                out << row << '\n' << style.wrap("    " + value, 4) << '\n';
            } else {
                out << row << value << '\n';
            }
        }
    }
}
} // namespace optic::compiler::lexer
