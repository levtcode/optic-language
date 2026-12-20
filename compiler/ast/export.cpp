#include "compiler/ast/view.hpp"
#include "compiler/ast/viewer.hpp"
#include "compiler/lexer/lexer.hpp"

#include <algorithm>
#include <format>
#include <ostream>

namespace optic::compiler::ast {
namespace {
// Escaping '<' also prevents source text from closing an HTML script element.
std::string quote(std::string_view text) {
    std::string result = "\"";
    for (std::size_t i = 0; i < text.size(); ++i) {
        const unsigned char c = text[i];
        if (c == '"' || c == '\\') {
            result += '\\';
            result += c;
        } else if (c < 32 || c == '<') {
            result += std::format("\\u{:04x}", c);
        } else if (c >= 128) {
            const unsigned length = c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
            const auto scalar = text.substr(i, length);
            if (lexer::is_scalar_character(scalar)) {
                result += scalar;
                i += length - 1;
            } else {
                result += std::format("\\u{:04x}", c);
            }
        } else {
            result += c;
        }
    }
    return result + '"';
}

void json_node(const Item& item, std::ostream& out) {
    const auto& span = item.span;
    out << "{\"kind\":" << quote(item.label.substr(0, item.label.find(' ')))
        << ",\"label\":" << quote(item.label) << ",\"role\":" << quote(item.role)
        << ",\"span\":{\"line\":" << span.line << ",\"column\":" << span.column
        << ",\"begin\":" << span.begin << ",\"end\":" << span.end << "},\"children\":[";
    bool first = true;
    for (const auto& child : item.children) {
        if (!first) {
            out << ',';
        }
        json_node(child, out);
        first = false;
    }
    out << "]}";
}

void json(std::span<const ModuleView> modules, std::ostream& out, bool source) {
    out << "{\"modules\":[";
    bool first = true;
    for (const auto& module : modules) {
        if (!first) {
            out << ',';
        }
        first = false;
        out << "{\"id\":" << module.tree.module << ",\"path\":" << quote(module.source.get_path());
        if (source) {
            out << ",\"source\":" << quote(module.source.get_buffer());
        }
        out << ",\"root\":";
        auto root = inspect(module.tree);
        root.span.end = module.source.get_buffer().size();
        json_node(root, out);
        out << '}';
    }
    out << "]}\n";
}

std::string xml(std::string_view value) {
    std::string result;
    for (char c : value) {
        switch (c) {
            case '&': result += "&amp;"; break;
            case '<': result += "&lt;"; break;
            case '>': result += "&gt;"; break;
            default: result += c;
        }
    }
    return result;
}

struct Box {
    std::string text;
    std::size_t parent, depth, y;
    int color;
};

struct Diagram {
    std::vector<Box> boxes;
    std::vector<std::size_t> widths;
    std::size_t next_y = 40;

    // Parents sit halfway between the first and last child. Use indices because
    // appending a subtree can reallocate the vector.
    std::size_t add(const Item& item, std::size_t parent, std::size_t depth) {
        const auto id = boxes.size();
        auto text = item.role.empty() ? item.label : item.role + " · " + item.label;
        if (depth) {
            text += std::format(" @{}:{}", item.span.line, item.span.column);
        }
        if (depth == widths.size()) {
            widths.push_back(0);
        }
        widths[depth] = std::max(widths[depth], 30 + text.size() * 9);
        boxes.push_back({std::move(text), parent, depth, next_y, item.ansi()});
        if (item.children.empty()) {
            next_y += 56;
        } else {
            const auto first_child = add(item.children.front(), id, depth + 1);
            auto last_child = first_child;
            for (std::size_t i = 1; i < item.children.size(); ++i) {
                last_child = add(item.children[i], id, depth + 1);
            }
            boxes[id].y = (first_child + last_child) / 2;
        }
        return boxes[id].y;
    }

    void dot(std::ostream& out) const {
        out << "digraph Optic {\n  rankdir=LR;\n  node [shape=box,style=rounded];\n";
        for (std::size_t i = 0; i < boxes.size(); ++i) {
            const auto& box = boxes[i];
            out << "  n" << i << " [label=\"" << lexer::escape_text(box.text) << "\"];\n";
            if (box.depth) {
                out << "  n" << box.parent << " -> n" << i << ";\n";
            }
        }
        out << "}\n";
    }

    void svg(std::ostream& out) const {
        std::vector<std::size_t> x;
        std::size_t width = 24;
        for (const auto size : widths) {
            x.push_back(width);
            width += size + 58;
        }
        out << "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" << width
            << "\" height=\"" << next_y << "\" viewBox=\"0 0 " << width << ' ' << next_y
            << "\">\n<title>Optic AST</title>\n"
               "<rect width=\"100%\" height=\"100%\" fill=\"#101722\"/>\n"
               "<g font-family=\"monospace\" font-size=\"14\">\n";
        for (const auto& box : boxes) {
            const auto left = x[box.depth];
            if (box.depth) {
                const auto y = boxes[box.parent].y;
                out << std::format("<path d=\"M{} {} h29 V{} H{}\" fill=\"none\" "
                                   "stroke=\"#64748b\"/>\n", left - 58, y, box.y, left);
            }
            constexpr const char* colors[] = {
                "#fda4af", "#86efac", "#fde68a", "#93c5fd", "#d8b4fe", "#67e8f9"};
            out << std::format("<rect x=\"{}\" y=\"{}\" width=\"{}\" height=\"38\" "
                               "rx=\"7\" fill=\"#1e293b\" stroke=\"#475569\"/>\n"
                               "<text x=\"{}\" y=\"{}\" fill=\"{}\" xml:space=\"preserve\">"
                               "{}</text>\n",
                               left, box.y - 19, widths[box.depth], left + 14, box.y + 5,
                               colors[box.color - 91], xml(box.text));
        }
        out << "</g></svg>\n";
    }
};
} // namespace

void export_trees(std::span<const ModuleView> modules, std::string_view format, std::ostream& out) {
    if (format == "json" || format == "html") {
        if (format == "html") {
            out << viewer_header;
        }
        json(modules, out, format == "html");
        if (format == "html") {
            out << viewer_footer;
        }
        return;
    }

    Diagram diagram;
    for (const auto& module : modules) {
        auto root = inspect(module.tree);
        root.label += " " + lexer::escape_text(module.source.get_path());
        diagram.add(root, 0, 0);
        diagram.next_y += 24;
    }
    if (format == "dot") {
        diagram.dot(out);
    } else {
        diagram.svg(out);
    }
}
} // namespace optic::compiler::ast
