#include "net/hash.h"

#include <windows.h>
#include <bcrypt.h>

#include <fstream>
#include <vector>

#include "util.h"

namespace vc {
namespace {
struct Sha {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE h = nullptr;
    bool ok = false;
    Sha() {
        ok = BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0 &&
             BCryptCreateHash(alg, &h, nullptr, 0, nullptr, 0, 0) == 0;
    }
    ~Sha() {
        if (h) BCryptDestroyHash(h);
        if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    }
    void add(const void* d, size_t n) { if (ok) BCryptHashData(h, (PUCHAR)d, (ULONG)n, 0); }
    std::string finish() {
        if (!ok) return {};
        unsigned char out[32];
        if (BCryptFinishHash(h, out, 32, 0) != 0) return {};
        return hex(out, 32);
    }
};
}  // namespace

std::string sha256_bytes(const std::string& data) {
    Sha s;
    s.add(data.data(), data.size());
    return s.finish();
}

std::string sha256_file(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    Sha s;
    std::vector<char> buf(1 << 20);
    while (f) {
        f.read(buf.data(), (std::streamsize)buf.size());
        if (f.gcount() > 0) s.add(buf.data(), (size_t)f.gcount());
    }
    return s.finish();
}
}  // namespace vc
