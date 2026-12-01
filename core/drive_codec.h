#pragma once

#include <string>
#include <string_view>

namespace hanvi {
    inline constexpr size_t max_compressed_snapshot_size = 256 * 1024 * 1024;

    // Returns an empty string if the snapshot should be uploaded as raw SQLite.
    std::string compress_drive_snapshot(std::string_view sqlite);
    // Accepts one zstd frame with a known content size. Empty means an invalid snapshot.
    std::string decompress_drive_snapshot(std::string_view compressed);
}
