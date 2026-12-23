#pragma once

#include <string>
#include <string_view>

namespace hanvi {
    inline constexpr size_t max_compressed_snapshot_size = 256 * 1024 * 1024;

    // The limit applies to the plain bytes. A frame can be slightly larger.
    size_t drive_payload_bound(size_t limit);

    std::string compress_drive_payload(std::string_view plain, size_t limit);

    std::string decompress_drive_payload(std::string_view compressed, size_t limit);

    // Returns an empty string if the snapshot cannot be compressed.
    std::string compress_drive_snapshot(std::string_view sqlite);

    // Accepts one zstd frame with a known content size. Empty means an invalid snapshot.
    std::string decompress_drive_snapshot(std::string_view compressed);
}
