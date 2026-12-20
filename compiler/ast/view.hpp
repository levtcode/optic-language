#pragma once

#include "compiler/ast/dump.hpp"

namespace optic::compiler::ast {
// Shared presentation tree. All formats use the same labels, roles and source ranges.
struct Item {
    std::string label;
    SourceSpan span;
    std::string role;
    std::vector<Item> children;

    Item(std::string label, SourceSpan span) : label(std::move(label)), span(span) {}
    int ansi() const;
};

Item inspect(const ModuleAST& module);
} // namespace optic::compiler::ast
