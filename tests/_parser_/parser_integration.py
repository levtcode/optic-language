"""Exercise parser/module ownership and syntax through the real compiler process."""
from pathlib import Path
import json
import xml.etree.ElementTree as ET
import subprocess
import sys
import tempfile
import unittest

OPTICC = Path(sys.argv[1]).resolve()
FIXTURES = Path(__file__).parent / "fixtures"
sys.argv = sys.argv[:1]


class ParserIntegration(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="optic parser ")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)

    def source(self, name, contents):
        path = self.root / name
        path.write_text(contents, encoding="utf-8")
        return path

    def compile(self, *files, mode="debug"):
        return subprocess.run([str(OPTICC), mode, "--color-diagnostics=disable", *map(str, files)],
                              capture_output=True, timeout=10)

    def test_default_and_explicit_tree(self):
        main = self.source("main.optic", "function main() { print(1 + 2) }")
        default = self.compile(main)
        self.assertEqual(default.returncode, 0, default.stderr)
        self.assertEqual(default.stdout, self.compile(main, "--ast=tree").stdout)
        self.assertIn("└── Function main".encode(), default.stdout)
        self.assertIn("├── Callee · Name print".encode(), default.stdout)
        self.assertNotIn(b"\x1b", default.stdout)
        colored = self.compile(main, "--color-diagnostics=enable")
        self.assertIn(b"\x1b[95mFunction main", colored.stdout)
        for option in ("--ast=other", "--ast", "--ast="):
            self.assertEqual(self.compile(main, option).returncode, 1)
        self.assertIn(b"requires debug", self.compile(main, "--ast=json", mode="build").stderr)

    def test_ast_documents(self):
        dep = self.source("dep.optic", "function identity(x) { return x }")
        text = 'import dep\nfunction main() { print("</script> & Ω") }'
        main = self.source("main.optic", text)
        def document(fmt):
            result = self.compile(main, "--ast=" + fmt, "--color-diagnostics=enable")
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertNotIn(b"Optic Compiler", result.stdout)
            self.assertNotIn(b"\x1b", result.stdout)
            return result.stdout.decode()

        modules = json.loads(document("json"))["modules"]
        self.assertEqual([m["path"] for m in modules], [str(dep), str(main)])
        function = modules[1]["root"]["children"][0]
        self.assertEqual(function["kind"], "Function")
        span = function["span"]
        self.assertEqual(text.encode()[span["begin"]:span["end"]].decode(), text.splitlines()[1])
        dot = document("dot")
        self.assertTrue(dot.startswith("digraph Optic"))
        self.assertIn("n0 -> n1", dot)
        svg = ET.fromstring(document("svg"))
        self.assertIn("</script> & Ω", "".join(svg.itertext()))
        html = document("html")
        data = html.split('id="data">', 1)[1].split('</script>', 1)[0]
        self.assertEqual(json.loads(data)["modules"][1]["source"], text)
        self.assertEqual(html.count("</script>"), 2)

        broken = self.source("broken.optic", "function bad(int x) { return x }")
        result = self.compile(broken, dep, "--ast=json")
        self.assertEqual(result.returncode, 1)
        self.assertIn(b"x: int", result.stderr)
        self.assertEqual(len(json.loads(result.stdout)["modules"]), 1)

    def test_fixtures(self):
        for category, status in (("valid", 0), ("invalid", 1)):
            sources = sorted((FIXTURES / category).glob("*.optic"))
            self.assertTrue(sources, f"Missing {category} parser fixtures")
            for source in sources:
                with self.subTest(source=source):
                    result = self.compile(source)
                    self.assertEqual(result.returncode, status, result.stderr)

    def test_each_module_has_its_own_ast(self):
        dep = self.source("dep.optic", "function helper() -> int {\n    return 42\n}\n")
        main = self.source("main.optic", 'import dep\nimport dep\nfunction main() { return helper() }\n')
        result = self.compile(main, dep)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.count(b"ModuleAST ["), 2)
        self.assertLess(result.stdout.index(b"Function helper"), result.stdout.index(b"Function main"))
        self.assertEqual(result.stdout.count(b"Function helper"), 1)
        for mode in ("build", "run"):
            result = self.compile(main, mode=mode)
            self.assertEqual(result.returncode, 1)
            self.assertIn(b"not implemented", result.stderr)
            self.assertNotIn(b"ModuleAST", result.stdout)

    def test_nested_imports_are_never_loaded(self):
        for source in ('function main() {\n    import missing\n}\n',
                       'function main() {\n    if true {\n        import missing\n    }\n}\n'):
            main = self.source("main.optic", source)
            result = self.compile(main)
            self.assertEqual(result.returncode, 1)
            self.assertIn(b"Imports are only allowed at module scope", result.stderr)
            self.assertNotIn(b"Cannot open module", result.stderr)

    def test_import_after_block_and_semicolon(self):
        self.source("dep.optic", "function dep() {}\n")
        main = self.source("main.optic", 'function main() {\n    return 0\n}\nimport dep; int x = 1\n')
        result = self.compile(main)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_multiple_imports_and_namespace_alias(self):
        self.source("system.optic", "function input() {}\n")
        self.source("utils.optic", "function is_numeric(s) -> bool { return true }\n")
        main = self.source("main.optic", 'import system as os, utils\nfunction main() {\n s = os::input(\"number: \")\n if (not utils::is_numeric(s)) { throw not_numeric_exception }\n}\n')
        result = self.compile(main)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.count(b"ModuleAST ["), 3)
        self.assertIn(b" as os", result.stdout)
        self.assertIn(b"Qualified input", result.stdout)

    def test_malformed_import_list_and_alias(self):
        for text in ("import io as\n", "import io,\n", "import io as os extra\n", "call(\nimport missing\n)\n"):
            source = self.source("bad-import.optic", text)
            result = self.compile(source)
            self.assertEqual(result.returncode, 1)
            self.assertNotIn(b"Cannot open module", result.stderr)

    def test_error_handling_syntax(self):
        self.source("system.optic", "function read() {}\n")
        main = self.source("main.optic", 'import system\nfunction main() {\n const size_t bytes = 1024\n buffer = \"\"\n try {\n  if (read(system::stdin, bytes, buffer.data()) != 0) { return 1 }\n } catch (system::stream_exception &exception) { throw exception }\n}\n')
        result = self.compile(main)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn(b"Catch system::stream_exception& exception", result.stdout)

    def test_dependency_syntax_error_is_located_in_its_file(self):
        dep = self.source("dep.optic", "function helper() {\n    int x =\n}\n")
        main = self.source("main.optic", "import dep\nfunction main() {}\n")
        result = self.compile(main)
        self.assertEqual(result.returncode, 1)
        self.assertIn(str(dep).encode(), result.stderr)
        self.assertIn(f"{dep}:3:1".encode(), result.stderr)
        self.assertIn(b"3 | }\n  | ^", result.stderr)
        self.assertNotIn(b"Function helper", result.stdout)

    def test_diagnostic_rendering_and_color_modes(self):
        source = self.source("render.optic", "function main() {\n\tint return\n}\n")
        for mode, colored in (("auto", False), ("disable", False), ("enable", True)):
            with self.subTest(mode=mode):
                result = subprocess.run(
                    [str(OPTICC), "debug", f"--color-diagnostics={mode}", str(source)],
                    capture_output=True, timeout=10)
                self.assertEqual(result.returncode, 1)
                self.assertEqual(b"\x1b[" in result.stderr, colored)
                if not colored:
                    self.assertIn(f"{source}:2:6".encode(), result.stderr)
                    self.assertIn(b"2 |     int return\n  |         ^~~~~~", result.stderr)
                    self.assertNotIn(b"Error: Error:", result.stderr)

    def test_lexer_and_preprocessor_excerpts(self):
        source = self.source("lex.optic", "function main() {\n\t@\n}\n")
        result = self.compile(source)
        self.assertIn(b"2 |     @\n  |     ^", result.stderr)
        source = self.source("imports.optic", "function main() {\n    import missing\n}\n")
        result = self.compile(source)
        self.assertIn(b"2 |     import missing\n  |     ^~~~~~", result.stderr)

    def test_lexical_error_does_not_hide_later_syntax_errors(self):
        for condition in ("1 < { 2:", "1 < - 2:"):
            with self.subTest(condition=condition):
                source = self.source("recovery.optic", f'while {condition}\n'
                    '    print("file1)\n\nfunction main() {\n'
                    '    arr = {1, 2, 3]\n    return 0\n}\n')
                result = self.compile(source)
                self.assertEqual(result.returncode, 1)
                self.assertIn(b"String not closed", result.stderr)
                self.assertIn(b"not allowed at module scope", result.stderr)
                self.assertIn(b"Expected '}' to close the collection", result.stderr)
                self.assertIn(f"{source}:5:19".encode(), result.stderr)
                self.assertNotIn(b"ModuleAST", result.stdout)
                if condition == "1 < - 2:":
                    self.assertIn(b"':' blocks are not supported", result.stderr)

    def test_global_blocks_are_rejected_and_local_blocks_are_valid(self):
        for statement in ("while true {}", "if true {}", "for (;;) {}", "{}"):
            with self.subTest(statement=statement):
                source = self.source("scope.optic", statement)
                result = self.compile(source)
                self.assertEqual(result.returncode, 1)
                self.assertIn(b"not allowed at module scope", result.stderr)
                source.write_text(f"function main() {{ {statement} }}")
                result = self.compile(source)
                self.assertEqual(result.returncode, 0, result.stderr)

    def test_failed_dependency_does_not_hide_other_modules_errors(self):
        self.source("dep.optic", 'string s = "unclosed\n')
        main = self.source("main.optic", 'import dep\nfunction main() { int return }\n')
        result = self.compile(main)
        self.assertEqual(result.returncode, 1)
        self.assertIn(b"String not closed", result.stderr)
        self.assertIn(b"Expected a variable name", result.stderr)
        self.assertIn(f"{main}:2:23".encode(), result.stderr)
        self.assertNotIn(b"ModuleAST", result.stdout)

    def test_negative_operand_and_collection_operand_remain_valid(self):
        source = self.source("operands.optic", "function main() {\n"
            "    while 1 < - 2 {}\n    x = 1 < {2: 3}\n}\n")
        result = self.compile(source)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_recover_missing_record_braces_before_function(self):
        source = self.source("broken.optic", "class d\n    private int 2\n\n"
                             "function main() {\n    f 1\n    ret 0\n}")
        other = self.source("other.optic", 'function hello(name) { print("hello " + name) }')
        result = self.compile(source, other)
        self.assertEqual(result.returncode, 1)
        errors = result.stderr.decode().split("Error: ")[1:]
        expected = [
            ("1:8", "Expected '{'"),
            ("2:17", "Expected a variable name"),
            ("4:1", "Expected '}'"),
            ("5:7", "Expected an operator"),
            ("6:5", "Did you mean 'return'?"),
        ]
        self.assertEqual(len(errors), len(expected), result.stderr)
        for error, (position, message) in zip(errors, expected):
            self.assertIn(f"{source}:{position}\n", error)
            self.assertIn(message, error)
        self.assertEqual(result.stdout.count(b"ModuleAST ["), 1)
        self.assertIn(b"Function hello", result.stdout)

    def test_return_annotation_and_ret_identifier(self):
        source = self.source("valid.optic", "class Item { private int value }\n"
                             "function compute(x: int) -> int { int ret = x + 1; return ret }\n"
                             "function main() { return compute(1) }")
        result = self.compile(source)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn(b"Function compute -> int", result.stdout)
        self.assertIn(b"Function main @", result.stdout)

    def test_misplaced_type_does_not_change_function_scope(self):
        source = self.source("getint.optic", "function getint(int x) {\n\treturn x\n}\n")
        other = self.source("hello.optic", "function hello(name) { print(name) }")
        result = self.compile(source, other)
        self.assertEqual(result.returncode, 1)
        self.assertEqual(result.stderr.count(b"Error:"), 1, result.stderr)
        self.assertIn(b"getint.optic:1:17", result.stderr)
        self.assertIn(b"x: int", result.stderr)
        self.assertIn(b"Function hello", result.stdout)
        self.assertNotIn(b"Function getint", result.stdout)

    def test_recover_header_and_body_independently(self):
        for header, error in (("function f(x:)", "Expected a type name"),
                              ("function f(a", "after a parameter"),
                              ("function f() ->", "Expected a type name"),
                              ("int main()", "Expected 'function'")):
            with self.subTest(header=header):
                source = self.source("header.optic", header + " {\n int = 2\n return 1\n}\n"
                                     "function g() { x 1 }")
                result = self.compile(source)
                self.assertEqual(result.returncode, 1)
                self.assertEqual(result.stderr.count(b"Error:"), 3, result.stderr)
                self.assertIn(error.encode(), result.stderr)
                self.assertIn(b"header.optic:2:6", result.stderr)
                self.assertIn(b"header.optic:5:18", result.stderr)

    def test_delimiter_recovery_preserves_outer_block(self):
        for statement in ("x = {1 2}", "print(\n  1 2,\n  3\n )",
                          "if x + ) { return 1 }", "for (i=0, i<3, i++) { print(i) }"):
            with self.subTest(statement=statement):
                source = self.source("block.optic", "function f() {\n " + statement +
                                     "\n int = 2\n return 1\n}")
                result = self.compile(source)
                self.assertEqual(result.returncode, 1)
                self.assertEqual(result.stderr.count(b"Error:"), 2, result.stderr)
                self.assertIn(b"Expected a variable name", result.stderr)

    def test_module_call_context(self):
        for expression in ("hello()", "os::print(1)", "a.b()", "1 + f()", "(f)()",
                           "f()[0]", "arr[f()]", "[foo()]", 'f"{foo()}"'):
            with self.subTest(expression=expression):
                source = self.source("calls.optic", expression)
                result = self.compile(source)
                self.assertEqual(result.returncode, 1)
                self.assertIn(b"not allowed at module scope", result.stderr)
                for context in ("x = %s", "int x = %s", "function f() { %s }"):
                    source.write_text(context % expression)
                    result = self.compile(source)
                    self.assertEqual(result.returncode, 0, result.stderr)

    def test_interpolation_positions_and_error_limit(self):
        for text, column in (('f"hi {x + }"', 11), ('f"hi {a @ b}"', 9), ('f"hi }"', 6)):
            source = self.source("strings.optic", text + "\n")
            result = self.compile(source)
            self.assertEqual(result.stderr.count(b"Error:"), 1, result.stderr)
            self.assertIn(f"strings.optic:1:{column}\n".encode(), result.stderr)
        source = self.source("strings.optic", r'string x = f"hi \q"')
        result = self.compile(source)
        self.assertEqual(result.stderr.count(b"Error:"), 1, result.stderr)
        self.assertIn(b"Unknown string escape", result.stderr)
        source = self.source("strings.optic", 'x = f"{x + }"\n' * 40)
        result = self.compile(source)
        self.assertEqual(result.stderr.count(b"Error:"), 32, result.stderr)
        self.assertIn(b"strings.optic:32:12", result.stderr)

    def test_operator_and_line_end_locations(self):
        source = self.source("targets.optic", "function f() {\n  42 = x\n  ++1\n  2++\n}")
        result = self.compile(source)
        self.assertEqual(result.stderr.count(b"Error:"), 3, result.stderr)
        for location in (b"2:6", b"3:3", b"4:4"):
            self.assertIn(b"targets.optic:" + location + b"\n", result.stderr)
        source.write_bytes(b"class X\r\n private int value\r\n}")
        result = self.compile(source)
        self.assertEqual(result.stderr.count(b"Error:"), 1, result.stderr)
        self.assertIn(b"targets.optic:1:8", result.stderr)
        self.assertIn(b"1 | class X\n  |        ^", result.stderr)

    def test_ast_literals_are_escaped(self):
        source = self.source("literal.optic", r'string x = "a\n\x1b"')
        result = self.compile(source)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn(rb'Literal StringLiteral "a\n\x1b"', result.stdout)
        self.assertNotIn(b"\x1b", result.stdout)

    def test_preprocessing_preserves_boundaries(self):
        for source_text, error in (("function f() { import missing }", b"module scope"),
                                   ("int x = 1 import missing", b"separator"),
                                   ("macro M { import missing }\n", b"Macros are currently disabled")):
            source = self.source("directives.optic", source_text + "\nfunction g() { int = 1 }")
            result = self.compile(source)
            self.assertEqual(result.returncode, 1)
            self.assertEqual(result.stderr.count(b"Error:"), 2, result.stderr)
            self.assertIn(error, result.stderr)
            self.assertIn(b"Expected a variable name", result.stderr)
            self.assertNotIn(b"Cannot open module", result.stderr)

    def test_unsupported_and_multiple_errors(self):
        source = self.source("bad.optic", "int = 1\nclass {}\nint = 2\n")
        result = self.compile(source)
        self.assertEqual(result.returncode, 1)
        self.assertGreaterEqual(result.stderr.count(b"Error:"), 2)
        self.assertNotIn(b"ModuleAST", result.stdout)


if __name__ == "__main__":
    unittest.main()
