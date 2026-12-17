// sha256_bytes / sha256_file for macOS and Linux (the Windows build uses BCrypt in net/hash.cpp).
#include <fstream>
#include <vector>

#include "net/hash.h"
#include "net/sha256_portable.h"

namespace vc {

std::string sha256_bytes(const std::string& data) {
    Sha256 s;
    s.add(data.data(), data.size());
    return s.finish();
}

std::string sha256_file(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    Sha256 s;
    std::vector<char> buf(1 << 20);
    while (f) {
        f.read(buf.data(), (std::streamsize)buf.size());
        if (f.gcount() > 0) s.add(buf.data(), (size_t)f.gcount());
    }
    return s.finish();
}

}  // namespace vc
