#include "usdcc/assets/hash.h"

#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

namespace usdcc::assets {

namespace {

const uint32_t kRound[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be,
    0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
    0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
    0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
    0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
    0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

inline uint32_t rotr(uint32_t value, int bits) { return (value >> bits) | (value << (32 - bits)); }

struct FileCloser {
    void operator()(std::FILE* file) const {
        if (file) std::fclose(file);
    }
};

std::FILE* openForReading(const std::filesystem::path& file) {
#if defined(_WIN32)
    // By its wide name: a path isn't in the machine's code page.
    return _wfopen(file.c_str(), L"rb");
#else
    return std::fopen(file.c_str(), "rb");
#endif
}

}  // namespace

Sha256::Sha256()
    : m_state{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19}, m_pending{} {}

void Sha256::block(const uint8_t* data) {
    uint32_t w[64];
    for (int i = 0; i < 16; ++i) {
        w[i] = (uint32_t(data[i * 4]) << 24) | (uint32_t(data[i * 4 + 1]) << 16) | (uint32_t(data[i * 4 + 2]) << 8) | uint32_t(data[i * 4 + 3]);
    }
    for (int i = 16; i < 64; ++i) {
        const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = m_state[0], b = m_state[1], c = m_state[2], d = m_state[3];
    uint32_t e = m_state[4], f = m_state[5], g = m_state[6], h = m_state[7];
    for (int i = 0; i < 64; ++i) {
        const uint32_t t1 = h + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + kRound[i] + w[i];
        const uint32_t t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    m_state[0] += a;
    m_state[1] += b;
    m_state[2] += c;
    m_state[3] += d;
    m_state[4] += e;
    m_state[5] += f;
    m_state[6] += g;
    m_state[7] += h;
}

void Sha256::update(const void* data, size_t size) {
    const uint8_t* bytes = static_cast<const uint8_t*>(data);
    m_bytes += size;
    if (m_pendingSize > 0) {
        const size_t take = size < 64 - m_pendingSize ? size : 64 - m_pendingSize;
        std::memcpy(m_pending + m_pendingSize, bytes, take);
        m_pendingSize += take;
        bytes += take;
        size -= take;
        if (m_pendingSize < 64) return;
        block(m_pending);
        m_pendingSize = 0;
    }
    for (; size >= 64; bytes += 64, size -= 64) block(bytes);
    if (size > 0) {
        std::memcpy(m_pending, bytes, size);
        m_pendingSize = size;
    }
}

std::array<uint8_t, 32> Sha256::digest() {
    // A 1 bit, zeros up to 56 bytes of a block, then the content's length in bits.
    const uint64_t bits = m_bytes * 8;
    uint8_t padding[72] = {0x80};
    const size_t zeros = (m_pendingSize < 56 ? 56 : 120) - m_pendingSize;
    for (int i = 0; i < 8; ++i) padding[zeros + i] = static_cast<uint8_t>(bits >> (56 - 8 * i));
    update(padding, zeros + 8);
    std::array<uint8_t, 32> out{};
    for (int i = 0; i < 8; ++i) {
        out[i * 4] = static_cast<uint8_t>(m_state[i] >> 24);
        out[i * 4 + 1] = static_cast<uint8_t>(m_state[i] >> 16);
        out[i * 4 + 2] = static_cast<uint8_t>(m_state[i] >> 8);
        out[i * 4 + 3] = static_cast<uint8_t>(m_state[i]);
    }
    return out;
}

namespace {

std::string hexOf(const std::array<uint8_t, 32>& digest) {
    static const char kHex[] = "0123456789abcdef";
    std::string hex(64, '0');
    for (size_t i = 0; i < digest.size(); ++i) {
        hex[i * 2] = kHex[digest[i] >> 4];
        hex[i * 2 + 1] = kHex[digest[i] & 15];
    }
    return hex;
}

}  // namespace

std::string sha256Hex(std::string_view content) {
    Sha256 hash;
    hash.update(content.data(), content.size());
    return hexOf(hash.digest());
}

Result<std::string> sha256HexOfFile(const std::filesystem::path& file, Cancel& cancel) {
    using Hex = Result<std::string>;
    const std::unique_ptr<std::FILE, FileCloser> opened(openForReading(file));
    if (!opened) return Hex::failure(Status::Error, "the file can't be read to hash it");
    Sha256 hash;
    std::vector<uint8_t> buffer(1 << 20);
    while (true) {
        if (cancel.cancelled()) return Hex::failure(Status::Cancelled);
        const size_t got = std::fread(buffer.data(), 1, buffer.size(), opened.get());
        if (got > 0) hash.update(buffer.data(), got);
        if (got < buffer.size()) {
            if (std::ferror(opened.get())) return Hex::failure(Status::Error, "the file couldn't be read to its end to hash it");
            break;
        }
    }
    return Hex::success(hexOf(hash.digest()));
}

}  // namespace usdcc::assets
