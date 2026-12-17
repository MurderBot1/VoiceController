#pragma once
// Self-contained SHA-256 (FIPS 180-4). Used for sha256_bytes/sha256_file on macOS/Linux and available on every OS so
// the Windows build can verify it against the BCrypt implementation.
#include <cstddef>
#include <cstdint>
#include <string>

namespace vc {

class Sha256 {
public:
    Sha256();
    void add(const void* data, size_t n);
    // Lower-case hex digest. The object must not be reused afterwards.
    std::string finish();

private:
    void block(const unsigned char* p);
    uint32_t h_[8];
    unsigned char buf_[64];
    size_t buf_len_ = 0;
    uint64_t total_ = 0;
};

}  // namespace vc
