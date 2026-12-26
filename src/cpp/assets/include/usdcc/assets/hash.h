#pragma once

// SHA-256 (FIPS 180-4), for the protocols: an asset server is told a file's hash before
// the file is sent, and its store takes only content that has it (docs/in-progress/ASSET_SERVER.md
// §5.2). One of our own, as this library has neither Qt nor a crypto library to ask.

#include "usdcc/assets/result.h"
#include "usdcc/assets/transport.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace usdcc::assets {

class Sha256 {
public:
    Sha256();
    // More of the content, in any pieces.
    void update(const void* data, size_t size);
    // The hash of everything so far. The object is done with after it.
    std::array<uint8_t, 32> digest();

private:
    void block(const uint8_t* data);

    uint32_t m_state[8];
    uint64_t m_bytes = 0;
    uint8_t m_pending[64];
    size_t m_pendingSize = 0;
};

// 64 lowercase hex digits.
std::string sha256Hex(std::string_view content);
// A file's, read in blocks: Cancelled when `cancel` says so on the way, Error when the
// file can't be read.
Result<std::string> sha256HexOfFile(const std::filesystem::path& file, Cancel& cancel);

}  // namespace usdcc::assets
