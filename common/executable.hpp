/** @file executable.hpp
 * @brief Locate the running tool independently of how it was launched.
 */
#pragma once

#include <filesystem>

namespace optic {
/// Absolute executable path, resolving symlinks when possible. Empty if unknown.
std::filesystem::path executable_path(const char* argv0);
} // namespace optic
