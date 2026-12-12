#include "drive_codec.h"

#include <zstd.h>

namespace hanvi {
    size_t drive_payload_bound(const size_t limit) {
        return limit <= max_compressed_snapshot_size ? ZSTD_compressBound(limit) : 0;
    }

    std::string compress_drive_payload(const std::string_view plain, const size_t limit) {
        if (plain.empty() || plain.size() > limit || limit > max_compressed_snapshot_size) return {};

        std::string compressed(ZSTD_compressBound(plain.size()), '\0');
        const auto size = ZSTD_compress(compressed.data(), compressed.size(), plain.data(), plain.size(), 9);
        if (ZSTD_isError(size)) return {};
        compressed.resize(size);
        return compressed;
    }

    std::string decompress_drive_payload(const std::string_view compressed, const size_t limit) {
        if (compressed.empty() || compressed.size() > drive_payload_bound(limit)) return {};
        const auto size = ZSTD_getFrameContentSize(compressed.data(), compressed.size());
        if (size == 0 || size > limit) return {};
        if (ZSTD_findFrameCompressedSize(compressed.data(), compressed.size()) != compressed.size()) return {};

        std::string plain(size, '\0');
        if (ZSTD_decompress(plain.data(), plain.size(), compressed.data(), compressed.size()) != plain.size())
            return {};
        return plain;
    }

    std::string compress_drive_snapshot(const std::string_view sqlite) {
        auto compressed = compress_drive_payload(sqlite, max_compressed_snapshot_size);
        if (compressed.size() > max_compressed_snapshot_size) return {};
        return compressed;
    }

    std::string decompress_drive_snapshot(const std::string_view compressed) {
        if (compressed.size() > max_compressed_snapshot_size) return {};
        return decompress_drive_payload(compressed, max_compressed_snapshot_size);
    }
}
