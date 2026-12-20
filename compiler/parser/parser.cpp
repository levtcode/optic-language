#include "compiler/parser/parser.hpp"
#include "compiler/lexer/lexer.hpp"
#include <algorithm>

namespace optic::compiler::parser {
using lexer::TokenType;
using enum TokenType;

namespace {
// An assignment consumes its result, including any calls within its value.
// Walk the completed expression so speculative casts and declarations stay silent.
const ast::CallExpr* unassigned_call(const ast::Expr& expr) {
    if (const auto* call = dynamic_cast<const ast::CallExpr*>(&expr)) {
        return call;
    }
    if (const auto* binary = dynamic_cast<const ast::BinaryExpr*>(&expr)) {
        if (const auto* call = unassigned_call(*binary->left)) {
            return call;
        }
        return unassigned_call(*binary->right);
    }
    if (const auto* index = dynamic_cast<const ast::IndexExpr*>(&expr)) {
        if (const auto* call = unassigned_call(*index->object)) {
            return call;
        }
        return unassigned_call(*index->index);
    }
    if (const auto* member = dynamic_cast<const ast::MemberExpr*>(&expr)) {
        return unassigned_call(*member->object);
    }
    if (const auto* unary = dynamic_cast<const ast::UnaryExpr*>(&expr)) {
        return unassigned_call(*unary->operand);
    }
    if (const auto* postfix = dynamic_cast<const ast::PostfixExpr*>(&expr)) {
        return unassigned_call(*postfix->operand);
    }
    if (const auto* cast = dynamic_cast<const ast::CastExpr*>(&expr)) {
        return unassigned_call(*cast->value);
    }
    if (const auto* unresolved = dynamic_cast<const ast::UnresolvedExpr*>(&expr)) {
        return unassigned_call(*unresolved->provisional);
    }
    auto scan = [](const auto& items) -> const ast::CallExpr* {
        for (const auto& item : items) {
            if (const auto* call = unassigned_call(*item)) {
                return call;
            }
        }
        return nullptr;
    };
    if (const auto* collection = dynamic_cast<const ast::CollectionExpr*>(&expr)) {
        return scan(collection->elements);
    }
    if (const auto* formatted = dynamic_cast<const ast::FormattedExpr*>(&expr)) {
        return scan(formatted->parts);
    }
    if (const auto* allocation = dynamic_cast<const ast::NewExpr*>(&expr)) {
        return scan(allocation->arguments);
    }
    return nullptr;
}

// Distinguish an illegal nested declaration from the next declaration
// following a missing block terminator.
bool has_enclosing_brace(TokenCursor cursor) {
    unsigned nesting = 0;
    while (!cursor.at(EndOfFile)) {
        const auto token = cursor.advance().type;
        if (token == LeftBrace) {
            ++nesting;
        } else if (token == RightBrace) {
            if (nesting == 0) {
                return true;
            }
            --nesting;
        }
    }
    return false;
}
} // namespace

Parser::Depth::Depth(Parser& parser)
    : parser(parser) {
    if (parser.depth >= max_nesting_depth) {
        parser.fail("Parser nesting exceeds 128 levels.");
    }
    ++parser.depth;
}

[[noreturn]] void Parser::fail(const std::string& message) {
    fail_at(cursor.peek(), message);
}

[[noreturn]] void Parser::fail_at(const lexer::token_t& token, const std::string& message) {
    diagnose(token, message);
    throw ParseError{};
}

void Parser::diagnose(const lexer::token_t& t, const std::string& message) {
    diagnose(ast::SourceSpan{id, t.offset, t.end_offset, t.line, t.column}, message);
}

void Parser::diagnose(const ast::SourceSpan& t, const std::string& message) {
    if (probing) {
        throw ParseError{};
    }
    const driver::SourceLocation loc{
        driver::SourceKind::BufferNoAST, module.get_path(), "", t.line, t.column};
    const auto source = module.get_buffer();
    const auto text = t.begin <= t.end && t.end <= source.size()
                          ? source.substr(t.begin, t.end - t.begin)
                          : std::string_view{};
    diagnostics.report(loc,
                       "Error: " + message,
                       "",
                       "",
                       driver::DiagnosticsLevel::Error,
                       driver::SourceLocationRange::from_text(loc, text));
    if (++errors >= max_syntax_errors) {
        throw LimitError{};
    }
}

const lexer::token_t& Parser::expect(TokenType t, const std::string& message) {
    if (!cursor.at(t)) {
        fail(message);
    }

    return cursor.advance();
}

ast::SourceSpan Parser::span(const lexer::token_t& start) const {
    return {id,
            start.offset,
            std::max(start.end_offset, cursor.previous().end_offset),
            start.line,
            start.column};
}

void Parser::skip_newlines() {
    while (cursor.accept(Newline));
}

void Parser::skip_separators() {
    while (cursor.accept(Newline) || cursor.accept(Semicolon));
}

void Parser::expect_statement_end() {
    if (cursor.accept(Semicolon)) {
        return;
    }

    if (cursor.at(Newline) || cursor.at(RightBrace) || cursor.at(EndOfFile)) {
        return;
    }
    if (can_start_operand(cursor.peek().type)) {
        fail("Expected an operator between expressions or a statement separator.");
    }
    fail("Expected a newline or ';' after the statement.");
}

void Parser::recover_statement(std::size_t begin) {
    // Reconstruct the delimiters still open at the error. A collection's closing
    // brace belongs to the failed statement, not to the surrounding block.
    std::vector<TokenType> pending;
    auto track = [&](TokenType type) {
        if (type == LeftParen) {
            pending.push_back(RightParen);
        } else if (type == LeftBracket) {
            pending.push_back(RightBracket);
        } else if (type == LeftBrace) {
            pending.push_back(RightBrace);
        } else if (!pending.empty() && type == pending.back()) {
            pending.pop_back();
        }
    };
    for (const auto& token : cursor.slice(begin, cursor.position())) {
        track(token.type);
    }

    const auto first = cursor.slice(begin, begin + 1).front().type;
    const bool has_body = first == ForLoop || first == If || first == WhileLoop ||
                          first == Function || first == Try || first == Catch ||
                          first == Else || first == Class || first == Struct ||
                          first == Public || first == Private || first == Protected;
    std::optional<std::size_t> next_line;
    while (!cursor.at(EndOfFile)) {
        if (cursor.at(Function) || cursor.at(Class) || cursor.at(Struct) || cursor.at(Alias)) {
            return;
        }
        if (cursor.position() > begin && cursor.previous().type == Newline) {
            if ((pending.empty() && !(has_body && cursor.at(LeftBrace))) ||
                is_builtin_type(cursor.peek().type) || cursor.at(Const) ||
                cursor.at(Return) || cursor.at(If) || cursor.at(WhileLoop) || cursor.at(ForLoop)) {
                break;
            }
            if (!next_line) {
                next_line = cursor.position();
            }
        }
        if (cursor.at(RightBrace) && (pending.empty() || pending.back() != RightBrace)) {
            // A mismatched '}' may have been used in place of ')' or ']'.
            // Only consume it if there is another brace for the enclosing block.
            if (!pending.empty() && cursor.previous().type != Newline) {
                auto after = cursor;
                after.advance();
                if (has_enclosing_brace(after)) {
                    cursor.advance();
                    return;
                }
            }
            break;
        }
        if (cursor.at(Semicolon) && !(first == ForLoop && !pending.empty())) {
            break;
        }
        if (has_body && cursor.at(LeftBrace) && depth + 2 < max_nesting_depth) {
            // A damaged header can still have a body with independent errors.
            try {
                parse_block();
            } catch (const ParseError&) {
                // A missing closing brace leaves the next declaration in the stream.
            }
            return;
        }
        const auto token = cursor.advance().type;
        track(token);
        if (pending.empty()) {
            next_line.reset();
            if (token == RightBrace || (token == Newline && !(has_body && cursor.at(LeftBrace)))) {
                return;
            }
        }
    }
    // With no matching delimiter, resume at the first possible statement.
    if (next_line) {
        cursor.restore(*next_line);
    }
}

std::unique_ptr<ast::ModuleAST> Parser::parse() {
    diagnostics.register_source(module.get_path(), module.get_buffer());
    const auto& tokens = module.get_tokens();

    if (tokens.empty() || tokens.back().type != EndOfFile ||
        std::count_if(
            tokens.begin(), tokens.end(), [](const auto& t) { return t.type == EndOfFile; }) != 1) {
        diagnostics.report({driver::SourceKind::BufferNoAST, module.get_path(), "", 1, 1},
                           "Error: Invalid parser token stream; expected exactly one final EOF.",
                           "",
                           "",
                           driver::DiagnosticsLevel::Error);
        return nullptr;
    }
    // Forward references affect only syntactic disambiguation, never type resolution.
    for (std::size_t i = 0; i + 1 < tokens.size(); ++i) {
        if ((tokens[i].type == Class || tokens[i].type == Struct || tokens[i].type == As) &&
            tokens[i + 1].type == Identifier) {
            type_names.insert(tokens[i + 1].value);
        }
    }

    auto result = std::make_unique<ast::ModuleAST>();
    result->module = id;

    try {
        skip_separators();

        while (!cursor.at(EndOfFile)) {
            const auto before = cursor.position();

            try {
                result->statements.push_back(parse_statement(true));
            } catch (const ParseError&) {
                recover_statement(before);
            }

            if (cursor.position() == before) {
                cursor.advance();
            }
            skip_separators();
        }
    } catch (const LimitError&) {
        return nullptr;
    }

    return errors == 0 ? std::move(result) : nullptr;
}

std::unique_ptr<ast::Block> Parser::parse_block(bool function_body) {
    Depth guard(*this);
    skip_newlines();
    const auto start = cursor.peek();
    const bool opened = cursor.accept(LeftBrace);
    if (!opened) {
        const auto message = cursor.at(Colon)
                                 ? "Expected '{' to begin a block. ':' blocks are not supported."
                                 : "Expected '{' to begin a block.";
        if (!function_body || cursor.at(Function) || cursor.at(Class) || cursor.at(Struct) ||
            cursor.at(EndOfFile) || cursor.at(Semicolon)) {
            fail(message);
        }
        diagnose(start, message);
        cursor.accept(Colon);
    }
    auto result = std::make_unique<ast::Block>(span(start));
    skip_separators();

    while (!cursor.at(RightBrace) && !cursor.at(EndOfFile)) {
        if (cursor.at(Function) || cursor.at(Class) || cursor.at(Struct)) {
            if (!opened) {
                break;
            }
            if (!has_enclosing_brace(cursor)) {
                fail("Expected '}' before the next module declaration.");
            }
        }
        const auto before = cursor.position();

        try {
            result->statements.push_back(parse_statement());
        } catch (const ParseError&) {
            recover_statement(before);
        }

        if (cursor.position() == before) {
            cursor.advance();
        }
        skip_separators();
    }

    if (!cursor.accept(RightBrace) && opened) {
        fail("Expected '}' to close the block.");
    }
    result->span = span(start);
    return result;
}

ast::StmtPtr Parser::parse_if_statement() {
    Depth guard(*this);
    const auto begin = cursor.position();
    const auto start = expect(If, "Expected 'if'.");
    auto result = std::make_unique<ast::IfStmt>(span(start));
    try {
        result->condition = parse_expression();
        result->then_branch = parse_block();
    } catch (const ParseError&) {
        // Keep a following else attached to this if after a malformed condition.
        recover_statement(begin);
    }
    skip_newlines();

    if (cursor.accept(Else)) {
        skip_newlines();

        if (cursor.at(If)) {
            result->else_branch = parse_if_statement();
        } else {
            result->else_branch = parse_block();
        }
    }
    result->span = span(start);
    return result;
}

ast::StmtPtr Parser::parse_statement(bool declarations) {
    Depth guard(*this);
    const auto start = cursor.peek();

    if (cursor.at(RightBrace)) {
        fail("Unmatched '}' at module scope.");
    }
    if (cursor.at(Else)) {
        fail("Unexpected 'else' without a matching 'if'.");
    }
    if (cursor.at(Catch)) {
        fail("Unexpected 'catch' without a matching 'try'.");
    }

    if (declarations && (cursor.at(LeftBrace) || cursor.at(If) || cursor.at(WhileLoop) ||
                         cursor.at(ForLoop) || cursor.at(Try) || cursor.at(Return) ||
                         cursor.at(Throw) || cursor.at(Break) || cursor.at(Continue))) {
        diagnose(start, "Executable statements and blocks are not allowed at module scope.");
    }

    if (cursor.at(Function)) {
        if (!declarations) {
            diagnose(start, "Nested function declarations are not supported.");
        }

        return parse_function();
    }

    if (cursor.at(Class) || cursor.at(Struct)) {
        if (!declarations) {
            diagnose(start, "Record declarations must be at module scope.");
        }

        return parse_record();
    }

    if (cursor.at(Alias)) {
        return parse_type_alias();
    }

    if (cursor.at(LeftBrace)) {
        return parse_block();
    }

    if (cursor.at(If)) {
        return parse_if_statement();
    }

    if (cursor.at(ForLoop)) {
        return parse_for_statement();
    }

    if (cursor.at(Try)) {
        return parse_try_statement();
    }

    if (cursor.accept(WhileLoop)) {
        auto result = std::make_unique<ast::WhileStmt>(span(start));
        result->condition = parse_expression();
        result->body = parse_block();
        result->span = span(start);
        return result;
    }

    if (cursor.accept(Return) || cursor.accept(Throw)) {
        ast::ExprPtr value;

        if (!cursor.at(Newline) && !cursor.at(Semicolon) && !cursor.at(RightBrace) &&
            !cursor.at(EndOfFile)) {
            value = parse_expression();
        }

        if (start.type == Throw && !value) {
            fail("Expected an exception expression after 'throw'.");
        }

        const auto location = span(start);
        expect_statement_end();

        if (start.type == Throw) {
            return std::make_unique<ast::ThrowStmt>(location, std::move(value));
        }

        return std::make_unique<ast::ReturnStmt>(location, std::move(value));
    }

    if (cursor.accept(Break)) {
        const auto location = span(start);
        expect_statement_end();
        return std::make_unique<ast::BreakStmt>(location);
    }

    if (cursor.accept(Continue)) {
        const auto location = span(start);
        expect_statement_end();
        return std::make_unique<ast::ContinueStmt>(location);
    }

    const auto declaration_kind = declaration_ahead();
    if (declaration_kind == DeclarationKind::TypedFunction) {
        return parse_function();
    }

    if (declaration_kind == DeclarationKind::Variable) {
        const bool unresolved_pointer = cursor.at(Identifier) && !type_names.contains(start.value);

        if (!unresolved_pointer) {
            return parse_variable_declaration();
        }

        const auto begin = cursor.position();
        const auto saved_probe = probing;
        auto declaration = parse_variable_declaration();
        const auto end = cursor.position();

        cursor.restore(begin);
        probing = true;
        ast::ExprPtr alternative;

        try {
            alternative = parse_expression();
            expect_statement_end();
        } catch (const ParseError&) {
            // A failed lookahead is expected; normal parsing reports real errors.
        }
        probing = saved_probe;
        const bool same_end = cursor.position() == end;
        cursor.restore(end);

        if (alternative && same_end) {
            return std::make_unique<ast::AmbiguousStmt>(
                span(start), std::move(declaration), std::move(alternative));
        }

        return declaration;
    }

    const auto begin = cursor.position();
    auto value = parse_expression();
    const auto location = span(start);
    if (start.type == Identifier && cursor.position() == begin + 1 &&
        start.value.size() >= 3 && std::string_view("return").starts_with(start.value) &&
        can_start_operand(cursor.peek().type)) {
        fail_at(start, "Unknown keyword '" + start.value + "'. Did you mean 'return'?");
    }
    expect_statement_end();
    if (declarations) {
        if (const auto* call = unassigned_call(*value)) {
            diagnose(call->span, "Standalone function calls are not allowed at module scope. "
                                 "Assign the result or move the call inside a function.");
        }
    }
    return std::make_unique<ast::ExprStmt>(location, std::move(value));
}

ast::ExprPtr Parser::check_expression_height(ast::ExprPtr value, unsigned height) {
    if (height > max_expression_height) {
        fail("Expression tree exceeds 256 levels.");
    }
    value->height = height;
    return value;
}
} // namespace optic::compiler::parser
