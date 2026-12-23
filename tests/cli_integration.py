"""Exercise the CLI/compiler contract with actual executables and isolated files.

Run through CTest, which supplies optic, opticc and the fixture executable paths.
Every subprocess has a timeout so a regression cannot leave a test hanging.
"""
import os
import re
from pathlib import Path
import shutil
import signal
import subprocess
import sys
import tempfile
import unicodedata
import unittest

OPTIC, OPTICC, FIXTURE = map(lambda arg: Path(arg).resolve(), sys.argv[1:4])
sys.argv = sys.argv[:1]


class CliIntegration(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="optic cli ")
        self.addCleanup(self.temp.cleanup)
        self.directory = Path(self.temp.name)
        self.env = os.environ.copy()
        self.env.pop("NO_COLOR", None)
        self.env["TERM"] = "xterm-256color"
        for key in ("OPTIC_COMPILER", "OPTIC_DEBUG_LAUNCHER", "OPTIC_TEST_EXIT", "OPTIC_TEST_SIGNAL"):
            self.env.pop(key, None)

    def run_tool(self, executable, *args):
        return subprocess.run([str(executable), *map(str, args)], cwd=self.directory,
                              env=self.env, capture_output=True, timeout=5)

    def source(self, name="source with spaces.optic", contents="function main() { return 1 }\n"):
        path = self.directory / name
        path.write_text(contents, encoding="utf-8")
        return path

    def assert_executable(self, result, expected):
        self.assertEqual(result.returncode, 0, result.stderr)
        lines = [line for line in result.stdout.decode().splitlines()
                 if line.startswith("  Executable  ")]
        self.assertEqual(lines, ["  Executable  " + expected.resolve().as_posix()])

    def test_help_version_and_usage(self):
        for executable, title, section in [(OPTIC, "Optic Toolchain", "Commands"),
                                           (OPTICC, "Optic Compiler", "Compiler Options")]:
            self.assertEqual(self.run_tool(executable).returncode, 2)
            for arg in ("help", "--help", "-h", "--version"):
                with self.subTest(executable=executable, arg=arg):
                    result = self.run_tool(executable, arg)
                    self.assert_executable(result, executable)
                    output = result.stdout.decode()
                    self.assertNotIn("\x1b", output)
                    self.assertIn(f"◆ {title}", output)
                    self.assertRegex(output, r"v\d+\.\d+\.\d+")
                    mode = "version" if arg == "--version" else "help"
                    self.assertIn(f"{executable.stem} · {mode}", output)
                    if mode == "help":
                        self.assertIn(f"━━ {section} ━", output)
            self.assertEqual(self.run_tool(executable, "unknown").returncode, 2)
        for mode in ("build", "run", "debug"):
            delegated = self.run_tool(OPTIC, mode, "--help")
            self.assert_executable(delegated, OPTICC)
            self.assertEqual(delegated.stdout, self.run_tool(OPTICC, "--help").stdout)

    def test_absolute_executable_paths(self):
        directory = self.directory / "tools with spaces"
        directory.mkdir()
        cli = directory / OPTIC.name
        compiler = directory / OPTICC.name
        shutil.copy2(OPTIC, cli)
        shutil.copy2(OPTICC, compiler)
        source = self.source()
        reference = self.run_tool(compiler, "debug", source)
        self.assert_executable(reference, compiler)
        for executable in (cli, compiler):
            relative = executable.relative_to(self.directory)
            self.assert_executable(self.run_tool(relative, "--help"), executable)
            result = self.run_tool(relative, "debug", source)
            self.assert_executable(result, compiler)
            self.assertEqual(result.stdout.splitlines()[4:], reference.stdout.splitlines()[4:])
        self.env["OPTIC_COMPILER"] = str(OPTICC)
        self.assert_executable(self.run_tool(cli, "debug", source), OPTICC)

    @unittest.skipIf(os.name == "nt", "POSIX PATH and symlink invocation")
    def test_executable_through_path_and_symlink(self):
        source = self.source()
        self.env["PATH"] = str(self.directory) + os.pathsep + self.env.get("PATH", "")
        for executable in (OPTIC, OPTICC):
            alias = self.directory / ("linked-" + executable.name)
            alias.symlink_to(executable)
            self.assert_executable(self.run_tool(alias.name, "--version"), executable)
            self.assert_executable(self.run_tool(alias.name, "debug", source), OPTICC)

    def test_unimplemented_commands(self):
        for command in ("install", "uninstall", "test"):
            result = self.run_tool(OPTIC, command)
            self.assertEqual(result.returncode, 1)
            self.assertIn(b"not implemented", result.stderr)

    def test_delegation_preserves_arguments_and_exit_code(self):
        self.env["OPTIC_COMPILER"] = str(FIXTURE)
        self.env["OPTIC_TEST_EXIT"] = "37"
        # No shell may interpret these as substitutions, separators or globbing.
        arguments = ["debug", "space name.optic", "", 'quote"here', "a\\b\\",
                     "$(touch injected)", "x; touch injected", "*", "--", "-file.optic"]
        result = self.run_tool(OPTIC, *arguments)
        self.assertEqual(result.returncode, 37)
        self.assertEqual(result.stdout.split(b"\0")[:-1], [x.encode() for x in arguments])
        self.assertIn(b"component stderr", result.stderr)
        self.assertFalse((self.directory / "injected").exists())

    def test_component_path_with_spaces(self):
        component = self.directory / FIXTURE.name
        shutil.copy2(FIXTURE, component)
        self.env["OPTIC_COMPILER"] = str(component)
        self.assertEqual(self.run_tool(OPTIC, "build", "a.optic").returncode, 0)

    def test_missing_component(self):
        self.env["OPTIC_COMPILER"] = str(self.directory / "missing-compiler")
        result = self.run_tool(OPTIC, "debug", "a.optic")
        self.assertEqual(result.returncode, 127)
        self.assertIn(b"cannot launch", result.stderr)
        self.assertEqual(self.run_tool(OPTIC, "--help").returncode, 0)

    def test_sibling_component_and_path_fallback(self):
        cli = self.directory / OPTIC.name
        component = self.directory / OPTICC.name
        shutil.copy2(OPTIC, cli)
        shutil.copy2(FIXTURE, component)
        self.env["OPTIC_TEST_EXIT"] = "23"
        self.assertEqual(self.run_tool(cli, "build", "a.optic").returncode, 23)
        search_dir = self.directory / "search path"
        search_dir.mkdir()
        component.rename(search_dir / component.name)
        self.env["PATH"] = str(search_dir) + os.pathsep + self.env.get("PATH", "")
        self.assertEqual(self.run_tool(cli, "build", "a.optic").returncode, 23)

    @unittest.skipIf(os.name == "nt", "POSIX signal statuses")
    def test_child_signal_status(self):
        self.env["OPTIC_COMPILER"] = str(FIXTURE)
        self.env["OPTIC_TEST_SIGNAL"] = "1"
        self.assertEqual(self.run_tool(OPTIC, "debug", "a.optic").returncode,
                         128 + signal.SIGTERM)

    def test_frontend_debug_and_option_values(self):
        self.env["OPTIC_COMPILER"] = str(OPTICC)
        source = self.source()
        result = self.run_tool(OPTIC, "debug", "--color-diagnostics=disable", "-g", "-g", source)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn(b"Representation", result.stdout)
        self.assertRegex(result.stdout, r"--color-diagnostics +│ disable".encode())
        self.assertRegex(result.stdout, r"-g +│ ● enabled".encode())
        self.assertIn(str(source).encode(), result.stdout)
        self.assertEqual(self.run_tool(OPTICC, "debug", source).returncode, 0)
        dash_source = self.source("-dash.optic")
        self.assertEqual(self.run_tool(OPTICC, "debug", "--", dash_source.name).returncode, 0)

    def test_configuration_table_and_default_states(self):
        source = self.source()
        result = self.run_tool(OPTICC, "debug", source)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("━━ Compiler Configuration ━".encode(), result.stdout)
        expected = (
            "  ◇ Input files (1)\n"
            f"    └── {source.as_posix()}\n"
            "\n  ◇ Options\n"
            "    Name                 │ Value\n"
            "    ─────────────────────┼────────\n"
            "    --color-diagnostics  │ auto\n"
            "\n  ◇ Flags\n"
            "    Name                 │ State\n"
            "    ─────────────────────┼───────────\n"
            "    -Wall                │ ○ disabled\n"
            "    -g                   │ ○ disabled\n\n"
        ).encode()
        self.assertIn(expected, result.stdout)
        self.assertNotIn(b"\x1b", result.stdout)
        repeated = self.run_tool(OPTICC, "debug", source)
        self.assertEqual(repeated.stdout, result.stdout)
        enabled = self.run_tool(OPTICC, "debug", "-Wall", "-g", source)
        self.assertEqual(enabled.returncode, 0, enabled.stderr)
        self.assertRegex(enabled.stdout, r"-Wall +│ ● enabled".encode())
        self.assertRegex(enabled.stdout, r"-g +│ ● enabled".encode())
        for mode in ("build", "run"):
            result = self.run_tool(OPTICC, mode, source)
            self.assertNotIn(b"Compiler Configuration", result.stdout)

    def test_debug_banner_matches_invocation(self):
        source = self.source()
        for exe, title, command in [(OPTIC, "Optic Toolchain", "optic"),
                                    (OPTICC, "Optic Compiler", "opticc")]:
            with self.subTest(executable=exe):
                result = self.run_tool(exe, "debug", "--ast=tree", source)
                self.assert_executable(result, OPTICC)
                output = result.stdout.decode()
                self.assertEqual(output.count("◆ Optic "), 1)
                self.assertIn(f"◆ {title}", output)
                self.assertIn(f"{command} · debug", output)
        for fmt in ("json", "dot", "svg", "html"):
            args = ("debug", "--ast=" + fmt, source)
            direct = self.run_tool(OPTICC, *args)
            delegated = self.run_tool(OPTIC, *args)
            self.assertEqual(direct.returncode, 0, direct.stderr)
            self.assertEqual(delegated.returncode, 0, delegated.stderr)
            self.assertEqual(delegated.stdout, direct.stdout)

    def test_debug_palette_and_alignment(self):
        source = self.source("colors.optic", "int x = 1 + 2\nx\n")
        colored = self.run_tool(OPTICC, "debug", "--color-diagnostics=enable", source)
        plain = self.run_tool(OPTICC, "debug", "--color-diagnostics=disable", source)
        self.assertEqual(colored.returncode, 0, colored.stderr)
        self.assertNotIn(b"\x1b", plain.stdout)
        self.assertEqual(re.sub(rb"\x1b\[\d+m", b"", colored.stdout).replace(b"enable\n", b"disable\n"),
                         plain.stdout)
        for tone, label in [(96, "━━ Preprocessed Tokens"), (90, "     1:1"), (94, "Int"),
                            (93, "Identifier"), (93, '"x"'), (93, "Name x"),
                            (92, "IntegerLiteral"), (92, "Literal IntegerLiteral"),
                            (91, "Plus"), (91, "Binary Plus"), (92, "✓ Debug completed")]:
            self.assertIn(f"\x1b[{tone}m{label}".encode(), colored.stdout)

    def terminal_output(self, *args, columns=40, color=True):
        import fcntl
        import pty
        import select
        import struct
        import termios
        import time

        master, slave = pty.openpty()
        try:
            fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", 24, columns, 0, 0))
            data = bytearray()
            with subprocess.Popen(args, cwd=self.directory, env=self.env, stdout=slave,
                                  stderr=subprocess.PIPE) as process:
                deadline = time.monotonic() + 5
                while process.poll() is None or select.select([master], [], [], 0)[0]:
                    if time.monotonic() > deadline:
                        process.kill()
                        self.fail("Timed out reading terminal output")
                    if select.select([master], [], [], 0.02)[0]:
                        data.extend(os.read(master, 4096))
                self.assertEqual(process.returncode, 0, process.stderr.read())
        finally:
            os.close(master)
            os.close(slave)
        self.assertEqual(b"\x1b[" in data, color)
        lines = re.sub(rb"\x1b\[\d+m", b"", data).decode().splitlines()
        for line in lines:
            width = sum(0 if unicodedata.combining(c) else
                        2 if unicodedata.east_asian_width(c) in "WF" else 1 for c in line)
            self.assertLessEqual(width, columns, line)
            if line.startswith(("━━", "==", "╭", "╰")) or (line.startswith("│") and line.endswith("│")):
                self.assertEqual(width, min(columns, 100), line)
        return lines

    @unittest.skipIf(os.name == "nt", "POSIX pseudo-terminal")
    def test_narrow_help_and_version(self):
        for executable in (OPTIC, OPTICC):
            for flag in ("--help", "--version"):
                for columns in (16, 24, 40, 120):
                    with self.subTest(executable=executable, flag=flag, columns=columns):
                        lines = self.terminal_output(executable, flag, columns=columns)
                        self.assertIn(executable.as_posix(), "".join(lines))
                        if columns == 16:
                            self.assertNotIn("╭", lines[0])
                        elif columns == 24:
                            self.assertRegex(lines[3], r"v\d+\.\d+\.\d+")
                            self.assertTrue(lines[4].startswith("╰"))

    @unittest.skipIf(os.name == "nt", "POSIX pseudo-terminal")
    def test_narrow_terminal(self):
        source = self.source("tiny.optic", '1\n"東京é東京é東京é東京é東京é"\n')
        for executable in (OPTIC, OPTICC):
            for columns in (16, 24, 40, 80):
                with self.subTest(executable=executable, columns=columns):
                    lines = self.terminal_output(executable, "debug", source.name, columns=columns)
                    output = "\n".join(lines)
                    self.assertIn(f"{executable.stem} · debug", output)
                    self.assertEqual(output.count("é"), 10)
                    self.assertEqual(output.count("東"), 10)
                    if columns == 16:
                        self.assertIn("━━ Config ━", output)
                    elif columns == 24:
                        self.assertIn("━━ Configuration ━", output)
                    elif columns == 40:
                        self.assertTrue(any("│ Value" in line and "Line:Col" in line for line in lines))
                        self.assertIn("✓ Debug completed", output)

    @unittest.skipIf(os.name == "nt", "POSIX locale and pseudo-terminal")
    def test_color_and_charset_are_independent(self):
        source = self.source("main.optic", "import lib\n1\n")
        self.source("lib.optic", "2\n")
        args = (OPTIC, "debug", source.name)
        colored = self.terminal_output(*args, columns=80)
        self.env["NO_COLOR"] = "1"
        plain = self.terminal_output(*args, columns=80, color=False)
        self.assertEqual(colored, plain)
        self.assertIn("◆ Optic Toolchain", plain[1])
        self.terminal_output(*args, "--color-diagnostics=enable", columns=80)
        self.env.pop("NO_COLOR")
        self.env["LC_ALL"] = "C"
        ascii_lines = self.terminal_output(*args, columns=80)
        self.assertIn("* Optic Toolchain", ascii_lines[1])
        self.assertEqual(ascii_lines[0], "+" + "-" * 78 + "+")
        output = "\n".join(ascii_lines[5:])
        self.assertTrue(output.isascii())
        self.assertIn("[OK] Imported [1] -> [2]", output)
        self.assertIn("== Abstract Syntax Tree", output)
        self.assertIn("Line:Col | Type", output)
        self.env.pop("LC_ALL")
        self.env["TERM"] = "dumb"
        self.assertEqual(self.terminal_output(*args, columns=80, color=False), ascii_lines)
        self.assertIn(b"[FAIL]", self.run_tool(OPTICC, "debug", "missing.optic").stdout)

    def test_ascii_decoration_preserves_source_and_ast_exports(self):
        source = self.source("values.optic", '"東京 ✓ ◆ │"\n')
        documents = {}
        for fmt in ("json", "dot", "svg", "html"):
            result = self.run_tool(OPTICC, "debug", "--ast=" + fmt, source)
            self.assertEqual(result.returncode, 0, result.stderr)
            documents[fmt] = result.stdout
        self.env["TERM"] = "dumb"
        result = self.run_tool(OPTICC, "debug", source)
        self.assertIn(b"== Preprocessed Tokens", result.stdout)
        self.assertIn('"東京 ✓ ◆ │"'.encode(), result.stdout)
        for fmt, expected in documents.items():
            self.assertEqual(self.run_tool(OPTICC, "debug", "--ast=" + fmt, source).stdout, expected)

    def test_debug_two_sources_in_vscode_through_cli(self):
        directory = self.directory / ".vscode"
        directory.mkdir()
        (directory / "file1.optic").write_text('import file2\nfunction main() { print(hello("levtcode")); return 0 }\n')
        (directory / "file2.optic").write_text('function hello(name: string) { return "Hola " + name + "!"; }\n')
        # Use sibling compiler discovery, as in optic debug .vscode/file1.optic .vscode/file2.optic.
        result = self.run_tool(OPTIC, "debug", ".vscode/file1.optic", ".vscode/file2.optic")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn(b"Executable  ", result.stdout)
        self.assertIn("✓ Imported [1] → [2]".encode(), result.stdout)
        self.assertIn("2 modules · 1 edge · 2 ready · 0 failed".encode(), result.stdout)
        self.assertIn("◇ Compilation order\n    → [2] .vscode/file2.optic\n    → [1] .vscode/file1.optic".encode(), result.stdout)
        self.assertEqual(len(re.findall(r'Identifier +│ "hello"'.encode(), result.stdout)), 2)

    def test_compiler_errors_and_backend_limitations(self):
        source = self.source()
        for arguments in (("debug",), ("debug", ""), ("debug", "--unknown", source),
                          ("debug", "--color-diagnostics=", source),
                          ("debug", "--color-diagnostics=true", source),
                          ("debug", "--color-diagnostics=invalid", source),
                          ("debug", "missing.optic"),
                          ("debug", self.source("wrong.txt")),
                          ("debug", self.source("comment.optic", "/* unclosed"))):
            with self.subTest(arguments=arguments):
                self.assertNotEqual(self.run_tool(OPTICC, *arguments).returncode, 0)
        for mode in ("build", "run"):
            result = self.run_tool(OPTICC, mode, source)
            self.assertEqual(result.returncode, 1)
            self.assertIn(b"not implemented", result.stderr)
            self.assertFalse(source.with_suffix(".exe").exists())


if __name__ == "__main__":
    unittest.main()
