#include "compiler/ast/view.hpp"
#include "common/terminal.hpp"
#include "compiler/lexer/lexer.hpp"
#include <algorithm>
#include <format>
#include <ostream>

namespace optic::compiler::ast {
namespace {
std::string type_name(const TypeRef& type) {
    std::string name = type.constant ? "const " : "";
    name += type.name;

    if (type.value_argument) {
        if (const auto* literal = dynamic_cast<const LiteralExpr*>(type.value_argument.get())) {
            name += lexer::escape_text(literal->value);
        } else if (const auto* symbol = dynamic_cast<const NameExpr*>(type.value_argument.get())) {
            name += symbol->name;
        } else {
            name += "<expression>";
        }
    }

    if (!type.arguments.empty()) {
        name += "[";

        for (const auto& argument : type.arguments) {
            if (name.back() != '[') {
                name += ", ";
            }
            name += type_name(argument);
        }
        name += "]";
    }

    for (const auto& alternative : type.alternatives) {
        if (!name.empty()) {
            name += " | ";
        }
        name += type_name(alternative);
    }
    name += std::string(type.pointers, '*');

    if (type.reference) {
        name += "&";
    }

    return name;
}

Item node(const Node& syntax_node) {
    Item result{"", syntax_node.span};
    auto child = [&](const auto& p, std::string role = {}) {
        if (p) {
            auto& item = result.children.emplace_back(node(*p));
            item.role = std::move(role);
        }
    };
    auto label = [&](std::string text) { result.label = std::move(text); };

    if (const auto* name = dynamic_cast<const NameExpr*>(&syntax_node)) {
        label("Name " + name->name);
    } else if (const auto* literal = dynamic_cast<const LiteralExpr*>(&syntax_node)) {
        label(std::string("Literal ") + lexer::to_string_token(literal->kind) +
              " \"" + lexer::escape_text(literal->value) + "\"");
    } else if (const auto* unary = dynamic_cast<const UnaryExpr*>(&syntax_node)) {
        label(std::string("Unary ") + lexer::to_string_token(unary->op));
        child(unary->operand);
    } else if (const auto* binary = dynamic_cast<const BinaryExpr*>(&syntax_node)) {
        label(std::string("Binary ") + lexer::to_string_token(binary->op));
        child(binary->left, "Left");
        child(binary->right, "Right");
    } else if (const auto* assignment = dynamic_cast<const AssignExpr*>(&syntax_node)) {
        label(std::string("Assign ") + lexer::to_string_token(assignment->op));
        child(assignment->target, "Target");
        child(assignment->value, "Value");
    } else if (const auto* member_access = dynamic_cast<const MemberExpr*>(&syntax_node)) {
        label(std::string(member_access->qualified ? "Qualified " : "Member ") +
              member_access->member);
        child(member_access->object);
    } else if (const auto* call = dynamic_cast<const CallExpr*>(&syntax_node)) {
        label("Call");
        child(call->callee, "Callee");

        for (const auto& a : call->arguments) {
            child(a, "Argument");
        }
    } else if (const auto* ambiguous_statement = dynamic_cast<const AmbiguousStmt*>(&syntax_node)) {
        label("DeclarationOrExpression");
        child(ambiguous_statement->declaration);
        child(ambiguous_statement->expression);
    } else if (const auto* unresolved_expression =
                   dynamic_cast<const UnresolvedExpr*>(&syntax_node)) {
        label("UnresolvedExpression");
        child(unresolved_expression->provisional);
    } else if (const auto* index = dynamic_cast<const IndexExpr*>(&syntax_node)) {
        label("Index");
        child(index->object, "Object");
        child(index->index, "Index");
    } else if (const auto* postfix = dynamic_cast<const PostfixExpr*>(&syntax_node)) {
        label(std::string("Postfix ") + lexer::to_string_token(postfix->op));
        child(postfix->operand);
    } else if (const auto* cast = dynamic_cast<const CastExpr*>(&syntax_node)) {
        label(std::string(cast->ambiguous ? "CastOrGrouping " : "Cast ") + type_name(cast->type));
        child(cast->value);
    } else if (const auto* allocation = dynamic_cast<const NewExpr*>(&syntax_node)) {
        label("New " + type_name(allocation->type));

        for (const auto& a : allocation->arguments) {
            child(a, "Argument");
        }
    } else if (const auto* formatted_string = dynamic_cast<const FormattedExpr*>(&syntax_node)) {
        label("FormattedString");

        for (const auto& part : formatted_string->parts) {
            child(part);
        }
    } else if (const auto* collection = dynamic_cast<const CollectionExpr*>(&syntax_node)) {
        const char* names[] = {
            "ArrayLiteral", "VectorLiteral", "TupleLiteral", "DictionaryLiteral", "EmptyBraces"};
        label(names[static_cast<unsigned>(collection->kind)]);

        for (const auto& e : collection->elements) {
            child(e);
        }
    } else if (const auto* loop = dynamic_cast<const ForStmt*>(&syntax_node)) {
        label("For");
        child(loop->initialization, "Initialization");
        child(loop->condition, "Condition");

        for (const auto& u : loop->updates) {
            child(u, "Update");
        }
        child(loop->body, "Body");
    } else if (const auto* declaration_group = dynamic_cast<const DeclGroup*>(&syntax_node)) {
        label("Declarations");

        for (const auto& d : declaration_group->declarations) {
            child(d);
        }
    } else if (const auto* alias = dynamic_cast<const AliasDecl*>(&syntax_node)) {
        label("Alias " + alias->name + " = " + type_name(*alias->type_target));
    } else if (const auto* record = dynamic_cast<const RecordDecl*>(&syntax_node)) {
        label(std::string(record->is_class ? "Class " : "Struct ") + record->name);

        for (const auto& m : record->members) {
            child(m.declaration, m.visibility);
        }
    } else if (const auto* try_statement = dynamic_cast<const TryStmt*>(&syntax_node)) {
        label("Try");
        child(try_statement->body);

        for (const auto& h : try_statement->handlers) {
            Item handler{"Catch " + type_name(h.type) + " " + h.name, h.span};
            handler.children.push_back(node(*h.body));
            result.children.push_back(std::move(handler));
        }
    } else if (const auto* throw_statement = dynamic_cast<const ThrowStmt*>(&syntax_node)) {
        label("Throw");
        child(throw_statement->value);
    } else if (const auto* block = dynamic_cast<const Block*>(&syntax_node)) {
        label("Block");

        for (const auto& s : block->statements) {
            child(s);
        }
    } else if (const auto* variable = dynamic_cast<const VariableDecl*>(&syntax_node)) {
        label("Variable " + variable->name + ": " + type_name(variable->type));
        child(variable->initializer, "Initializer");
    } else if (const auto* function = dynamic_cast<const FunctionDecl*>(&syntax_node)) {
        label(std::string(function->constructor ? "Constructor " : "Function ") + function->name +
              (function->return_type ? " -> " + type_name(*function->return_type) : ""));
        for (const auto& p : function->parameters) {
            result.children.emplace_back(
                "Parameter " + p.name + ": " + (p.type ? type_name(*p.type) : "<inferred>"),
                p.span);
        }
        child(function->body, "Body");
    } else if (const auto* if_statement = dynamic_cast<const IfStmt*>(&syntax_node)) {
        label("If");
        child(if_statement->condition, "Condition");
        child(if_statement->then_branch, "Then");
        child(if_statement->else_branch, "Else");
    } else if (const auto* loop = dynamic_cast<const WhileStmt*>(&syntax_node)) {
        label("While");
        child(loop->condition, "Condition");
        child(loop->body, "Body");
    } else if (const auto* return_statement = dynamic_cast<const ReturnStmt*>(&syntax_node)) {
        label("Return");
        child(return_statement->value);
    } else if (const auto* expression_statement = dynamic_cast<const ExprStmt*>(&syntax_node)) {
        label("Expression");
        child(expression_statement->expression);
    } else if (dynamic_cast<const BreakStmt*>(&syntax_node)) {
        label("Break");
    } else if (dynamic_cast<const ContinueStmt*>(&syntax_node)) {
        label("Continue");
    }
    return result;
}

void print_tree(const Item& item, std::ostream& out, terminal::Style style, const std::string& prefix,
                bool last, std::size_t depth) {
    const auto& g = style.symbols();
    const auto step = terminal::display_width(g.guide);
    const bool compact = style.interactive && depth * step > style.width / 2;
    std::string line;
    if (depth) {
        // Keep the depth visible even when the full tree prefix would crowd out the node.
        const auto indent = compact ? std::format("[{}] ", depth) : prefix;
        line += style.paint(terminal::dim, indent + (last ? g.last : g.branch));
    }
    if (!item.role.empty()) {
        line += style.paint(terminal::dim, item.role + g.separator);
    }
    const std::string_view label = item.label;
    auto split = label.size();
    if (label.starts_with("Variable ") || label.starts_with("Function ")) {
        const std::string_view separator = label.starts_with("Variable ") ? ": " : " -> ";
        if (const auto pos = label.find(separator); pos != label.npos) {
            split = pos + separator.size();
        }
    }
    line += style.paint(item.ansi(), label.substr(0, split));
    line += style.paint(terminal::type, label.substr(split));
    if (depth) {
        line += style.paint(terminal::dim, std::format(" @{}:{}", item.span.line, item.span.column));
    }
    const auto hanging = style.width < 24 ? 2 : std::min(depth * step, style.width / 3);
    out << style.wrap(line, hanging) << '\n';

    const auto indent = !depth || compact ? "" : prefix + (last ? std::string(step, ' ') : g.guide);
    for (std::size_t i = 0; i < item.children.size(); ++i) {
        print_tree(item.children[i], out, style, indent, i + 1 == item.children.size(), depth + 1);
    }
}
} // namespace

int Item::ansi() const {
    const auto kind = label.substr(0, label.find(' '));
    if (kind == "Name" || kind == "Member" || kind == "Qualified") {
        return terminal::name;
    }
    if (kind == "Literal") {
        return terminal::literal;
    }
    if (kind == "Binary" || kind == "Unary" || kind == "Assign" || kind == "Postfix") {
        return terminal::operation;
    }
    if (kind == "Parameter" || kind == "Alias" || kind == "Cast") {
        return terminal::type;
    }
    if (kind == "Function" || kind == "Class" || kind == "Struct" ||
        kind == "Variable" || kind == "Constructor") {
        return terminal::declaration;
    }
    return terminal::accent;
}

Item inspect(const ModuleAST& module) {
    Item root{"ModuleAST [" + std::to_string(module.module) + "]", {module.module, 0, 0, 1, 1}};
    for (const auto& statement : module.statements) {
        root.children.push_back(node(*statement));
    }
    return root;
}

void dump(const ModuleAST& module, std::ostream& out, terminal::Style style) {
    print_tree(inspect(module), out, style, "", true, 0);
}
} // namespace optic::compiler::ast
