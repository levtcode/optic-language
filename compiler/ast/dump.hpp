#pragma once

#include "compiler/ast/ast.hpp"
#include <iosfwd>
#include <span>
#include <string_view>

namespace optic::compiler::ast {
/// Deterministic tree representation for debug inspection and contract tests.
void dump(const ModuleAST& module, std::ostream& out, bool color = false);

struct ModuleView {
    const ModuleAST& tree;
    const driver::Module& source;
};

void export_trees(std::span<const ModuleView> modules, std::string_view format, std::ostream& out);
} // namespace optic::compiler::ast
