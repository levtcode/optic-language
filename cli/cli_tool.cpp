/**
 * @file cli_tool.cpp
 * @brief Command routing and user-facing help for the optic executable.
 */
#include "cli/cli_tool.hpp"
#include "cli/process.hpp"
#include "common/terminal.hpp"

#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace optic::cli {

void CliTool::print_usage(const char* argv0) {
    const auto style = terminal::stdout_style();
    style.banner(std::cout, terminal::Tool::Toolchain, "help", argv0);
    std::cout << style.section("Commands")
              << style.wrap("  " + style.paint(terminal::accent, "optic <command> [arguments]"), 2) << "\n\n";
    style.help_entry(std::cout, "build <files>", "Analyze sources. Code generation is pending.");
    style.help_entry(std::cout, "run <files>", "Analyze sources. Execution is pending.");
    style.help_entry(std::cout, "debug <files>", "Inspect tokens and syntax trees with --ast=<format>.");
    style.help_entry(std::cout, "help, --help, -h", "Show this help.");
    style.help_entry(std::cout, "--version", "Show the toolchain version.");
    std::cout << '\n' << style.subsection("Not implemented") << '\n';
    style.help_entry(std::cout, "install", "Install a package.");
    style.help_entry(std::cout, "uninstall", "Remove a package.");
    style.help_entry(std::cout, "test", "Run tests.");
    std::cout << style.section("Compiler Help", "Help");
    for (const auto command : {"build", "run", "debug"}) {
        std::cout << style.wrap("  optic " + style.paint(terminal::name, command) + " --help", 2) << '\n';
    }
}

int CliTool::run(int argc, char* argv[]) const {
    if (argc < 2) {
        print_usage(argv[0]);
        return 2;
    }

    const std::string_view command(argv[1]);
    if (command == "help" || command == "--help" || command == "-h") {
        if (argc != 2) {
            std::cerr << "optic: help takes no arguments.\n";
            return 2;
        }
        print_usage(argv[0]);
        return 0;
    }

    if (command == "--version") {
        if (argc != 2) {
            return 2;
        }
        terminal::stdout_style().banner(std::cout, terminal::Tool::Toolchain, "version", argv[0]);
        return 0;
    }

    if (command == "install" || command == "uninstall" || command == "test") {
        std::cerr << "optic: command '" << command << "' is not implemented.\n";
        return 1;
    }

    if (command != "build" && command != "run" && command != "debug") {
        std::cerr << "optic: unknown command '" << command << "'. See optic --help.\n";
        return 2;
    }

    std::vector<std::string> arguments;
    for (int i = 1; i < argc; ++i) {
        arguments.emplace_back(argv[i]);
    }

    return run_process(compiler_executable(argv[0]), arguments);
}

} // namespace optic::cli
