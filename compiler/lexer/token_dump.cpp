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

std::string representation(const token_t& token) {
    if (token.type == TokenType::EndOfFile) {
        return "—";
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

    const auto& tokens = source.get_tokens();
    out << style.subsection() << source.display_name(style, id)
        << style.paint(terminal::dim, " · " + terminal::quantity(source.token_count(), "token")) << "\n\n";

    const auto bar = style.paint(terminal::dim, " │ ");
    std::string_view value_header = "Representation";
    if (position_width + type_width + value_header.size() + 8 > style.width) {
        value_header = "Value";
    }
    out << "  " << style.paint(terminal::accent, std::format("{:>{}}", position_header, position_width))
        << bar << style.paint(terminal::accent, std::format("{:<{}}", type_header, type_width))
        << bar << style.paint(terminal::accent, value_header) << "\n  "
        << style.table_rule({position_width, type_width, value_header.size()}) << '\n';
    for (const auto& token : tokens) {
        const auto tone = token_color(token.type);
        out << "  " << style.paint(terminal::dim, std::format("{:>{}}", position(token), position_width))
            << bar << style.paint(tone, std::format("{:<{}}", to_string_token(token.type), type_width))
            << bar << style.paint(tone, representation(token)) << '\n';
    }
}
} // namespace optic::compiler::lexer
