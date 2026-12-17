#pragma once
#include <filesystem>
#include <string>

namespace vc {
// Lower-case hex SHA-256 (empty string on failure).
std::string sha256_file(const std::filesystem::path& p);
std::string sha256_bytes(const std::string& data);
}  // namespace vc
