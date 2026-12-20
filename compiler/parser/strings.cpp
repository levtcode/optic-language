#include "compiler/lexer/lexer.hpp"
#include "compiler/parser/parser.hpp"
#include <algorithm>

namespace optic::compiler::parser {
using enum lexer::TokenType;

ast::ExprPtr Parser::parse_embedded_expression(const std::string& source,
                                               const lexer::token_t& origin) {
    driver::Module fragment(module.get_path());
    driver::DiagnosticsEngine lexical_errors;
    fragment.set_buffer(source);
    lexer::Lexer(fragment, lexical_errors).tokenize_layout(fragment.get_tokens());

    auto relocate = [&](auto& location) {
        if (location.line == 1) {
            location.column += origin.column - 1;
        }
        location.line += origin.line - 1;
    };

    if (lexical_errors.has_errors()) {
        const auto& error = lexical_errors.entries().front();
        auto location = origin;
        location.line = error.loc.line;
        location.column = error.loc.column;
        relocate(location);
        auto message = std::string_view(error.msg);
        if (message.starts_with("Error: ")) {
            message.remove_prefix(7);
        }
        fail_at(location, std::string(message));
    }

    for (auto& token : fragment.get_tokens()) {
        token.offset += origin.offset;
        token.end_offset += origin.offset;
        relocate(token);
    }

    // Borrow the original module for nested literal spans; no copy of its source.
    Parser parser(id, module, diagnostics, fragment.get_tokens());
    parser.depth = depth;
    parser.type_names = type_names;
    parser.soft_lines = 1;
    parser.probing = probing;
    parser.errors = errors;

    try {
        parser.skip_newlines();
        auto value = parser.parse_expression();
        parser.skip_newlines();
        parser.expect(EndOfFile, "Unexpected token inside formatted-string expression.");
        errors = parser.errors;
        return value;
    } catch (const ParseError&) {
        errors = parser.errors;
        throw;
    }
}

ast::ExprPtr Parser::parse_formatted_string() {
    Depth guard(*this);
    const auto start = cursor.advance();
    const auto quoted = expect(StringLiteral, "Expected a formatted string body.");
    const auto source = module.get_buffer();
    const auto body_start = quoted.offset + 1;
    if (quoted.end_offset <= body_start || quoted.end_offset > source.size() ||
        source[quoted.end_offset - 1] != '"') {
        // The lexer already diagnosed the unterminated literal.
        return std::make_unique<ast::FormattedExpr>(span(start));
    }
    const auto body = source.substr(body_start, quoted.end_offset - body_start - 1);

    auto result = std::make_unique<ast::FormattedExpr>(span(start));
    auto origin = lexer::token_t(StringLiteral, "", quoted.line, quoted.column + 1);

    std::size_t scanned = 0;
    auto origin_at = [&](std::size_t index) {
        while (scanned < index) {
            if (body[scanned++] == '\n') {
                ++origin.line;
                origin.column = 1;
            } else {
                ++origin.column;
            }
        }

        origin.offset = origin.end_offset = body_start + index;
        return origin;
    };

    std::string literal;
    std::size_t literal_start = 0;

    auto flush = [&](std::size_t end) {
        if (literal.empty()) {
            return;
        }
        driver::Module segment(module.get_path());
        driver::DiagnosticsEngine lexical_errors;
        segment.set_buffer("\"" + literal + "\"");
        lexer::Lexer(segment, lexical_errors).tokenize(segment.get_tokens());

        if (lexical_errors.has_errors()) {
            // The outer lexer already reported invalid escapes in the source.
            literal.clear();
            return;
        }

        const auto origin = origin_at(literal_start);
        ast::SourceSpan location{id, origin.offset, body_start + end, origin.line, origin.column};
        result->parts.push_back(std::make_unique<ast::LiteralExpr>(
            location, StringLiteral, segment.get_tokens()[0].value));

        literal.clear();
    };

    for (std::size_t i = 0; i < body.size();) {
        if (literal.empty()) {
            literal_start = i;
        }

        if (body[i] == '\\' && i + 1 < body.size()) {
            literal += body[i++];
            literal += body[i++];
            continue;
        }

        if ((body[i] == '{' || body[i] == '}') && i + 1 < body.size() && body[i + 1] == body[i]) {
            literal += body[i];
            i += 2;
            continue;
        }

        if (body[i] == '}') {
            fail_at(origin_at(i), "Unmatched '}' in formatted string.");
        }

        if (body[i] != '{') {
            literal += body[i++];
            continue;
        }
        flush(i);
        const auto begin = i + 1;
        i = lexer::interpolation_end(body, begin);
        if (i == std::string_view::npos) {
            fail_at(origin_at(begin - 1), "Unclosed formatted-string expression.");
        }
        try {
            result->parts.push_back(parse_embedded_expression(
                std::string(body.substr(begin, i - begin)), origin_at(begin)));
        } catch (const ParseError&) {
            // Each interpolation has a known end, so later ones can be checked.
            if (probing) {
                throw;
            }
        }
        ++i;
    }
    flush(body.size());
    unsigned height = 1;

    for (const auto& part : result->parts) {
        height = std::max(height, part->height + 1);
    }

    return check_expression_height(std::move(result), height);
}
} // namespace optic::compiler::parser
