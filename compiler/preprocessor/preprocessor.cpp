/** @file preprocessor.cpp
 * @brief Module loading and token preprocessing with source-preserving imports.
 */
#include "preprocessor.hpp"
#include "compiler/driver/compiler_instance.hpp"
#include "compiler/lexer/lexer.hpp"

#include <algorithm>
#include <format>
#include <fstream>
#include <iostream>
#include <iterator>

namespace optic::compiler::preprocessor {
using namespace driver;
using lexer::TokenType;

void Preprocessor::trace(const std::string& message, terminal::Color tone, bool last) const {
    if (context.config().debug_trace()) {
        const auto style = context.config().debug_style;
        const auto& g = style.symbols();
        const bool deep = style.interactive && trace_depth * terminal::display_width(g.guide) > style.width / 3;
        const auto indent = deep ? std::format("[{}] ", trace_depth) : terminal::repeat(g.guide, trace_depth);
        const auto prefix = indent + (last ? g.last : g.branch);
        const auto line = "  " + style.paint(terminal::dim, prefix) + style.paint(tone, message);
        std::cout << style.wrap(line, 4) << '\n';
    }
}

void Preprocessor::error(const Module& module, const lexer::token_t& token, const std::string& message) {
    trace(std::format("{} @{}:{} {}", context.config().debug_style.symbols().error,
                      token.line, token.column, lexer::escape_text(message)),
          terminal::failure);

    const SourceLocation loc{SourceKind::BufferNoAST, module.get_path(), "", token.line, token.column};
    context.diagnostics().report(
        loc,
        "Error: " + message,
        "",
        "",
        DiagnosticsLevel::Error,
        SourceLocationRange::from_text(loc, token.value));
}

ModuleID Preprocessor::load(const std::filesystem::path& path, const SourceLocation& loc) {
    auto& graph = context.modules();

    if (const auto existing = graph.find_module(path); existing != invalid_module_id) {
        trace(std::format("Reusing module [{}]", existing), terminal::accent);
        return existing;
    }

    auto fail = [&](const std::string& message) {
        trace(std::format("{} Load failed: {}", context.config().debug_style.symbols().error,
                          lexer::escape_text(message)), terminal::failure);
        context.diagnostics().report(loc, "Error: " + message, "", "", DiagnosticsLevel::Error);
        return invalid_module_id;
    };

    if (path.extension() != OPTIC_EXTENSION) {
        return fail("'" + path.generic_string() + "' is not a valid Optic source file; expected '.optic'.");
    }

    std::error_code status_error;

    if (!std::filesystem::is_regular_file(path, status_error)) {
        return fail("Cannot open module '" + path.generic_string() + "': expected a regular source file.");
    }

    std::ifstream file(path, std::ios::binary);

    if (!file) {
        return fail("Cannot open module '" + path.generic_string() + "'.");
    }

    std::string buffer{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};

    if (file.bad()) {
        return fail("Cannot read module '" + path.generic_string() + "'.");
    }

    auto module = std::make_unique<Module>(ModuleGraph::path_key(path));
    module->set_buffer(std::move(buffer));

    return graph.add_module(std::move(module));
}

bool Preprocessor::process(ModuleID id, std::size_t depth) {
    auto& module = *context.modules().get_module(id);

    const auto& g = context.config().debug_style.symbols();
    if (module.state() == ModuleState::Ready) {
        trace(std::format("{} Already processed module [{}]", g.ok, id), terminal::success);
        return true;
    }

    if (module.state() == ModuleState::Failed) {
        trace(std::format("{} Already failed module [{}]", g.error, id), terminal::failure);
        return false;
    }

    if (depth >= max_import_depth) {
        error(module, {TokenType::Import, "import", 1, 1}, "Import nesting exceeds 256 modules.");
        module.set_state(ModuleState::Failed);
        return false;
    }

    if (context.config().debug_trace()) {
        trace(std::format("{} Loading {}", g.arrow, module.display_name(context.config().debug_style, id)));
        ++trace_depth;
        trace("Source  " + terminal::quantity(module.get_buffer().size(), "byte"));
    }

    module.set_state(ModuleState::Processing);

    const auto errors_before = context.diagnostics().error_count();
    std::vector<lexer::token_t> input;

    tokenize_module(id, input);

    module.clear_imports();
    filter_tokens(id, input, depth);
    module.mark_parser_input_ready();

    const bool success = context.diagnostics().error_count() == errors_before;
    module.set_state(success ? ModuleState::Ready : ModuleState::Failed);

    if (context.config().debug_trace()) {
        trace(std::format("{} {} [{}]{}{}", success ? g.ok : g.error, success ? "Processed" : "Failed",
                          id, g.separator, terminal::quantity(module.token_count(), "token")),
              success ? terminal::success : terminal::failure, true);
        --trace_depth;
    }

    return success;
}

void Preprocessor::tokenize_module(ModuleID id, std::vector<lexer::token_t>& input) {
    auto& module = *context.modules().get_module(id);
    const auto errors_before = context.diagnostics().error_count();

    lexer::Lexer(module, context.diagnostics()).tokenize_layout(input);
    lexical_tokens += input.size() - 1;

    trace("Lexed   " + terminal::quantity(input.size() - 1, "token"));

    auto& output = module.get_tokens();
    output.clear();

    if (context.diagnostics().error_count() != errors_before) {
        trace("Lexing reported errors for module [" + std::to_string(id) +
              "]; retaining recoverable tokens for parsing.", terminal::failure);
    }
}

void Preprocessor::filter_tokens(ModuleID id, std::span<const lexer::token_t> input, std::size_t depth) {
    auto& module = *context.modules().get_module(id);
    auto& output = module.get_tokens();
    
    unsigned braces = 0;
    unsigned parens = 0;
    unsigned brackets = 0;

    // Preserve the final EOF even when a directive fails or macro processing stops.
    for (std::size_t cursor = 0; cursor + 1 < input.size();) {
        const auto& token = input[cursor++];

        if (token.type == TokenType::Import) {
            const bool nested = braces != 0 || parens != 0 || brackets != 0;
            const auto start = cursor;
            const bool at_boundary = cursor == 1 || input[cursor - 2].type == TokenType::Newline ||
                                     input[cursor - 2].type == TokenType::Semicolon ||
                                     input[cursor - 2].type == TokenType::RightBrace;

            while (cursor + 1 < input.size() && input[cursor].line == token.line &&
                   input[cursor].type != TokenType::Semicolon &&
                   input[cursor].type != TokenType::Newline) {
                if (nested && (input[cursor].type == TokenType::RightBrace ||
                               input[cursor].type == TokenType::RightParen ||
                               input[cursor].type == TokenType::RightBracket)) {
                    break;
                }
                ++cursor;
            }

            // Preserve closing delimiters and separators for parser recovery.
            if (nested || !at_boundary) {
                ++import_requests;
                error(module, token, nested ? "Imports are only allowed at module scope."
                                            : "Expected a statement separator before 'import'.");
                continue;
            }

            const auto arguments = input.subspan(start, cursor - start);
            if (cursor + 1 < input.size() && input[cursor].type == TokenType::Semicolon) {
                ++cursor;
            }
            process_import_statement(id, token, arguments, depth);
            continue;
        }

        if (token.type == TokenType::Macro) {
            error(module, token, "Macros are currently disabled.");
            // Skip the disabled definition without evaluating directives inside it.
            while (cursor + 1 < input.size() && input[cursor].type != TokenType::LeftBrace &&
                   input[cursor].type != TokenType::Newline &&
                   input[cursor].type != TokenType::Semicolon &&
                   input[cursor].type != TokenType::RightBrace) {
                ++cursor;
            }
            if (cursor + 1 < input.size() && input[cursor].type == TokenType::Newline &&
                input[cursor + 1].type == TokenType::LeftBrace) {
                ++cursor;
            }
            if (input[cursor].type == TokenType::LeftBrace) {
                unsigned nesting = 0;
                do {
                    const auto type = input[cursor++].type;
                    if (type == TokenType::LeftBrace) {
                        ++nesting;
                    } else if (type == TokenType::RightBrace) {
                        --nesting;
                    }
                } while (nesting && cursor + 1 < input.size());
            }
            continue;
        }

        if (token.type == TokenType::LeftBrace) {
            ++braces;
        }

        if (token.type == TokenType::RightBrace && braces != 0) {
            --braces;
        }

        if (token.type == TokenType::LeftParen) {
            ++parens;
        }

        if (token.type == TokenType::RightParen && parens != 0) {
            --parens;
        }

        if (token.type == TokenType::LeftBracket) {
            ++brackets;
        }

        if (token.type == TokenType::RightBracket && brackets != 0) {
            --brackets;
        }

        output.push_back(token);
    }

    output.push_back(input.back());
}

bool Preprocessor::run(const std::vector<std::string>& input_files) {
    const auto errors_before = context.diagnostics().error_count();
    import_requests = imports_completed = lexical_tokens = 0;

    const auto style = context.config().debug_style;
    const auto& g = style.symbols();
    if (context.config().debug_trace()) {
        const auto start = std::format("  {} {}", g.major,
                                       style.width < 28 ? "Start" : "Starting preprocessing");
        std::cout << style.section("Preprocessor Tracing", "Preprocessing", "Trace")
                  << style.wrap(style.paint(terminal::accent, start), 2) << '\n';
        trace(std::format("Imports enabled{}macros disabled", g.separator), terminal::dim);
    }

    for (const auto& path : input_files) {
        const auto id = load(path, {SourceKind::Stdin, "", "", 0, 0});

        if (id != invalid_module_id) {
            process(id, 0);
        }
    }

    if (!context.modules().topological_sort()) {
        context.diagnostics().report(
            {}, "Error: Invalid module dependency graph.", "", "", DiagnosticsLevel::Error);
    }

    const bool success = context.diagnostics().error_count() == errors_before;

    if (context.config().debug_trace()) {
        const auto tone = success ? terminal::success : terminal::failure;
        const auto mark = success ? g.ok : g.error;
        const auto phase = style.width < 36 ? "" : "Preprocessing ";
        trace(std::format("{} {}{}", mark, phase, success ? "completed" : "failed"), tone, true);
        const auto status = std::format("  {} {}", mark, success ? "Success" : "Failed");
        std::cout << style.section("Preprocessor Summary", "Summary")
                  << style.wrap(style.paint(tone, status)) << "\n\n";
        const bool compact = style.width < 24;
        const std::string_view indent = style.width < 27 ? "" : "  ";
        const std::size_t label_width = compact ? 10 : 19;
        const auto fixed = indent.size() + label_width + 3;
        const auto digits = std::min<std::size_t>(4, style.width > fixed ? style.width - fixed : 1);
        const auto bar = style.paint(terminal::dim, std::format(" {} ", g.vertical));
        auto row = [&](std::string_view label, std::size_t count, bool problem = false) {
            const auto color = problem ? (count ? terminal::failure : terminal::dim) : terminal::accent;
            const auto value = style.paint(color, std::format("{:>{}}", count, digits));
            std::cout << style.wrap(std::format("{}{:<{}}{}{}", indent, label, label_width, bar, value))
                      << '\n';
        };
        row(compact ? "Files" : "Input files", input_files.size());
        row(compact ? "Modules" : "Loaded modules", context.modules().size());
        row(compact ? "Imports" : "Import requests", import_requests);
        row(compact ? "Successful" : "Successful imports", imports_completed);
        row(compact ? "Failed" : "Failed imports", import_requests - imports_completed, true);
        row(compact ? "Tokens" : "Lexical tokens", lexical_tokens);
        row(compact ? "Errors" : "New errors", context.diagnostics().error_count() - errors_before, true);
    }

    return success;
}
} // namespace optic::compiler::preprocessor
