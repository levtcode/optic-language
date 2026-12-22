/** @file executable.cpp
 * @brief Native executable discovery with a command-line fallback.
 */
#include "common/executable.hpp"

#include <cstdlib>
#include <string_view>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#endif

namespace optic {
namespace {
std::filesystem::path system_executable() {
#ifdef _WIN32
    std::vector<wchar_t> buffer(32768);
    const auto size = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (size > 0 && size < buffer.size()) {
        return std::wstring(buffer.data(), size);
    }
#elif defined(__linux__)
    std::error_code error;
    auto path = std::filesystem::read_symlink("/proc/self/exe", error);
    if (!error) {
        return path;
    }
#elif defined(__APPLE__)
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::vector<char> buffer(size);
    if (_NSGetExecutablePath(buffer.data(), &size) == 0) {
        return buffer.data();
    }
#endif
    return {};
}

std::filesystem::path from_arguments(const char* argv0) {
    const std::filesystem::path command(argv0 ? argv0 : "");
    if (command.empty() || command.has_parent_path()) {
        return command;
    }
#ifndef _WIN32
    // A bare command can be anywhere on PATH, including a relative directory.
    if (const char* env = std::getenv("PATH")) {
        std::string_view paths(env);
        while (true) {
            const auto end = paths.find(':');
            const auto candidate = std::filesystem::path(paths.substr(0, end)) / command;
            std::error_code error;
            if (std::filesystem::is_regular_file(candidate, error) &&
                access(candidate.c_str(), X_OK) == 0) {
                return candidate;
            }
            if (end == paths.npos) {
                break;
            }
            paths.remove_prefix(end + 1);
        }
    }
#endif
    return {};
}
} // namespace

std::filesystem::path executable_path(const char* argv0) {
    auto path = system_executable();
    if (path.empty()) {
        path = from_arguments(argv0);
    }
    if (path.empty()) {
        return {};
    }
    std::error_code error;
    const auto resolved = std::filesystem::canonical(path, error);
    if (!error) {
        return resolved;
    }
    // A running program can outlive its on-disk file.
    return std::filesystem::absolute(path, error);
}
} // namespace optic
