/** @file preprocessor.cpp
 * @brief Module loading and token preprocessing with source-preserving imports.
 */
#include "preprocessor.hpp"
#include "compiler/driver/compiler_instance.hpp"
#include "compiler/lexer/lexer.hpp"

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
        const auto prefix = terminal::repeat("│   ", trace_depth) + (last ? "└── " : "├── ");
        std::cout << "  " << style.paint(terminal::dim, prefix) << style.paint(tone, message) << '\n';
    }
}

void Preprocessor::error(const Module& module, const lexer::token_t& token, const std::string& message) {
    trace(std::format("✗ @{}:{} {}", token.line, token.column, lexer::escape_text(message)),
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
        trace("✗ Load failed: " + lexer::escape_text(message), terminal::failure);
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

    if (module.state() == ModuleState::Ready) {
        trace(std::format("✓ Already processed module [{}]", id), terminal::success);
        return true;
    }

    if (module.state() == ModuleState::Failed) {
        trace(std::format("✗ Already failed module [{}]", id), terminal::failure);
        return false;
    }

    if (depth >= max_import_depth) {
        error(module, {TokenType::Import, "import", 1, 1}, "Import nesting exceeds 256 modules.");
        module.set_state(ModuleState::Failed);
        return false;
    }

    if (context.config().debug_trace()) {
        trace("→ Loading " + module.display_name(context.config().debug_style, id));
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
        trace(std::format("{} [{}] · {}", success ? "✓ Processed" : "✗ Failed",
                          id, terminal::quantity(module.token_count(), "token")),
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
    if (context.config().debug_trace()) {
        std::cout << style.section("Preprocessor Tracing")
                  << style.paint(terminal::accent, "  ◆ Starting preprocessing") << '\n';
        trace("Imports enabled · macros disabled", terminal::dim);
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
        trace(success ? "✓ Preprocessing completed" : "✗ Preprocessing failed",
              success ? terminal::success : terminal::failure, true);
        std::cout << style.section("Preprocessor Summary")
                  << (success ? style.paint(terminal::success, "  ✓ Success")
                              : style.paint(terminal::failure, "  ✗ Failed")) << "\n\n";
        auto row = [&](std::string_view label, std::size_t count, bool problem = false) {
            const auto color = problem ? (count ? terminal::failure : terminal::dim) : terminal::accent;
            std::cout << std::format("  {:<19}", label) << style.paint(terminal::dim, " │ ")
                      << style.paint(color, std::format("{:>4}", count)) << '\n';
        };
        row("Input files", input_files.size());
        row("Loaded modules", context.modules().size());
        row("Import requests", import_requests);
        row("Successful imports", imports_completed);
        row("Failed imports", import_requests - imports_completed, true);
        row("Lexical tokens", lexical_tokens);
        row("New errors", context.diagnostics().error_count() - errors_before, true);
    }

    return success;
}
} // namespace optic::compiler::preprocessor
