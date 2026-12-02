#include "drive_codec.h"

#include <zstd.h>

namespace hanvi {
    std::string compress_drive_snapshot(const std::string_view sqlite) {
        if (sqlite.empty() || sqlite.size() > max_compressed_snapshot_size) return {};

        std::string compressed(ZSTD_compressBound(sqlite.size()), '\0');
        const auto size = ZSTD_compress(compressed.data(), compressed.size(), sqlite.data(), sqlite.size(), 9);
        if (ZSTD_isError(size) || size > max_compressed_snapshot_size) return {};
        compressed.resize(size);
        return compressed;
    }

    std::string decompress_drive_snapshot(const std::string_view compressed) {
        const auto size = ZSTD_getFrameContentSize(compressed.data(), compressed.size());
        if (size == 0 || size > max_compressed_snapshot_size) return {};
        if (ZSTD_findFrameCompressedSize(compressed.data(), compressed.size()) != compressed.size()) return {};

        std::string sqlite(static_cast<size_t>(size), '\0');
        if (ZSTD_decompress(sqlite.data(), sqlite.size(), compressed.data(), compressed.size()) != sqlite.size()) return {};
        return sqlite;
    }
}
