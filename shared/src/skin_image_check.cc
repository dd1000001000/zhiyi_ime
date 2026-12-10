// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Whole-file checks of skin pictures: the loader reads only headers, a cut-off or damaged file
// has to be found by reading the rest.

#include <cxxime/skin_package.h>

#include <miniz.h>

#include <cstring>
#include <memory>
#include <vector>

namespace cxxime {
namespace {

SkinImageCheck damaged(const char* zh, const char* en) {
    SkinImageCheck check;
    check.ok = false;
    check.zh = zh;
    check.en = en;
    return check;
}

std::uint32_t big_endian32(const unsigned char* p) {
    return (static_cast<std::uint32_t>(p[0]) << 24) | (static_cast<std::uint32_t>(p[1]) << 16) |
           (static_cast<std::uint32_t>(p[2]) << 8) | p[3];
}

// Bytes of the filtered pixel rows of an image (each row has a filter byte) as the PNG header says.
std::uint64_t png_raw_size(std::uint32_t width, std::uint32_t height, int channels, int depth,
                           bool interlaced) {
    const auto rows = [&](std::uint64_t w, std::uint64_t h) -> std::uint64_t {
        if (w == 0 || h == 0) return 0;
        return h * (1 + (w * channels * depth + 7) / 8);
    };
    if (!interlaced) return rows(width, height);
    // Adam7: start and step of the seven passes.
    static const int kPass[7][4] = {{0, 0, 8, 8}, {4, 0, 8, 8}, {0, 4, 4, 8}, {2, 0, 4, 4},
                                    {0, 2, 2, 4}, {1, 0, 2, 2}, {0, 1, 1, 2}};
    std::uint64_t total = 0;
    for (const auto& pass : kPass) {
        const std::uint64_t w = width > static_cast<std::uint32_t>(pass[0])
                                    ? (width - pass[0] + pass[2] - 1) / pass[2]
                                    : 0;
        const std::uint64_t h = height > static_cast<std::uint32_t>(pass[1])
                                    ? (height - pass[1] + pass[3] - 1) / pass[3]
                                    : 0;
        total += rows(w, h);
    }
    return total;
}

struct Chunk {
    const unsigned char* data;
    std::size_t size;
};

SkinImageCheck check_png(const unsigned char* bytes, std::size_t size) {
    static const unsigned char kSignature[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (size < 8 || std::memcmp(bytes, kSignature, 8) != 0) {
        return damaged("不是 PNG 文件", "not a PNG file");
    }
    std::size_t position = 8;
    bool first = true, header = false, data_started = false, data_ended = false, ended = false;
    bool palette = false;
    std::uint32_t width = 0, height = 0;
    int channels = 0, depth = 0, color = 0;
    bool interlaced = false;
    std::vector<Chunk> data;
    while (position < size && !ended) {
        if (size - position < 12) {
            return damaged("文件在一个数据块中间结束（不完整）",
                           "the file ends inside a chunk (it is incomplete)");
        }
        const unsigned char* chunk = bytes + position;
        const std::uint32_t length = big_endian32(chunk);
        if (length > 0x7FFFFFFFu || size - position - 12 < length) {
            return damaged("文件在一个数据块中间结束（不完整）",
                           "the file ends inside a chunk (it is incomplete)");
        }
        const bool critical = (chunk[4] & 0x20) == 0;
        const std::uint32_t stored = big_endian32(chunk + 8 + length);
        const std::uint32_t computed = static_cast<std::uint32_t>(
            mz_crc32(MZ_CRC32_INIT, chunk + 4, static_cast<std::size_t>(length) + 4));
        const bool is_header = std::memcmp(chunk + 4, "IHDR", 4) == 0;
        if (first && !is_header) return damaged("缺少 IHDR 数据块", "the IHDR chunk is missing");
        if (critical && stored != computed) {
            return damaged("数据块的校验和不对（文件损坏）",
                           "a chunk has a wrong checksum (the file is damaged)");
        }
        const unsigned char* body = chunk + 8;
        if (is_header) {
            if (!first || length != 13) return damaged("IHDR 数据块不对", "the IHDR chunk is wrong");
            width = big_endian32(body);
            height = big_endian32(body + 4);
            depth = body[8];
            color = body[9];
            interlaced = body[12] == 1;
            switch (color) {
            case 0: channels = 1; break;
            case 2: channels = 3; break;
            case 3: channels = 1; break;
            case 4: channels = 2; break;
            case 6: channels = 4; break;
            default: channels = 0; break;
            }
            const bool depth_ok = depth == 1 || depth == 2 || depth == 4 || depth == 8 || depth == 16;
            const bool pair_ok = channels != 0 && depth_ok &&
                                 (color == 0 || (color == 3 ? depth <= 8 : depth >= 8)) &&
                                 body[10] == 0 && body[11] == 0 && body[12] <= 1;
            if (!pair_ok || width == 0 || height == 0 || width > 0x7FFFFFFFu || height > 0x7FFFFFFFu) {
                return damaged("IHDR 数据块不对", "the IHDR chunk is wrong");
            }
            header = true;
        } else if (std::memcmp(chunk + 4, "PLTE", 4) == 0) {
            palette = true;
        } else if (std::memcmp(chunk + 4, "IDAT", 4) == 0) {
            if (data_ended) {
                return damaged("像素数据块不连续", "the pixel data chunks are not consecutive");
            }
            if (color == 3 && !palette) return damaged("缺少调色板", "the palette is missing");
            data_started = true;
            data.push_back({body, length});
        } else if (std::memcmp(chunk + 4, "IEND", 4) == 0) {
            ended = true;
        }
        if (data_started && std::memcmp(chunk + 4, "IDAT", 4) != 0) data_ended = true;
        first = false;
        position += 12 + static_cast<std::size_t>(length);
    }
    if (!header) return damaged("缺少 IHDR 数据块", "the IHDR chunk is missing");
    if (data.empty()) return damaged("没有像素数据", "there is no pixel data");
    if (!ended) {
        return damaged("文件没有结束标记（不完整）", "the file has no end marker (it is incomplete)");
    }

    // The pixel data: one zlib stream over all the IDAT chunks, inflated through a 32 KB window.
    const std::uint64_t expected = png_raw_size(width, height, channels, depth, interlaced);
    auto inflater = std::make_unique<tinfl_decompressor>();
    tinfl_init(inflater.get());
    std::vector<mz_uint8> window(TINFL_LZ_DICT_SIZE);
    std::size_t window_at = 0;
    std::uint64_t produced = 0;
    bool done = false;
    for (std::size_t i = 0; i < data.size() && !done; ++i) {
        const bool last = i + 1 == data.size();
        const mz_uint8* in = data[i].data;
        std::size_t left = data[i].size;
        for (;;) {
            std::size_t in_size = left;
            std::size_t out_size = window.size() - window_at;
            const tinfl_status status = tinfl_decompress(
                inflater.get(), in, &in_size, window.data(), window.data() + window_at, &out_size,
                TINFL_FLAG_PARSE_ZLIB_HEADER | (last ? 0 : TINFL_FLAG_HAS_MORE_INPUT));
            in += in_size;
            left -= in_size;
            window_at = (window_at + out_size) % window.size();
            produced += out_size;
            if (produced > expected) {
                return damaged("像素数据比图片尺寸需要的多", "there is more pixel data than the size needs");
            }
            if (status == TINFL_STATUS_DONE) {
                done = true;
                break;
            }
            if (status < 0) {
                return damaged("像素数据损坏（解压失败或校验和不对）",
                               "the pixel data is damaged (it does not inflate, or its checksum is wrong)");
            }
            if (status == TINFL_STATUS_NEEDS_MORE_INPUT) break;  // the next chunk; at the last: incomplete
            if (in_size == 0 && out_size == 0) {
                return damaged("像素数据损坏", "the pixel data is damaged");
            }
        }
    }
    if (!done || produced != expected) {
        return damaged("像素数据不完整（比图片尺寸需要的少）",
                       "the pixel data is incomplete (less than the size needs)");
    }
    return {};
}

SkinImageCheck check_jpeg(const unsigned char* bytes, std::size_t size) {
    if (size < 4 || bytes[0] != 0xFF || bytes[1] != 0xD8) return damaged("不是 JPEG 文件", "not a JPEG file");
    const SkinImageCheck cut = damaged("文件在中间结束（不完整）", "the file ends early (it is incomplete)");
    std::size_t position = 2;
    bool frame = false;
    int scans = 0;
    for (;;) {
        if (position >= size) return cut;
        if (bytes[position] != 0xFF) return damaged("JPEG 结构不对", "the JPEG structure is wrong");
        while (position < size && bytes[position] == 0xFF) ++position;  // fill bytes
        if (position >= size) return cut;
        const unsigned char marker = bytes[position++];
        if (marker == 0xD9) {
            if (!frame || scans == 0) return damaged("没有图像数据", "there is no image data");
            return {};
        }
        if (marker == 0x00 || marker == 0xD8) return damaged("JPEG 结构不对", "the JPEG structure is wrong");
        if (marker == 0x01 || (marker >= 0xD0 && marker <= 0xD7)) continue;
        if (size - position < 2) return cut;
        const std::size_t length = (static_cast<std::size_t>(bytes[position]) << 8) | bytes[position + 1];
        if (length < 2) return damaged("JPEG 结构不对", "the JPEG structure is wrong");
        if (size - position < length) return cut;
        if (marker >= 0xC0 && marker <= 0xCF && marker != 0xC4 && marker != 0xC8 && marker != 0xCC) {
            frame = true;
        }
        position += length;
        if (marker != 0xDA) continue;
        if (!frame) return damaged("JPEG 结构不对", "the JPEG structure is wrong");
        // The entropy-coded data of the scan: up to the next marker that is not a restart.
        const std::size_t scan_start = position;
        for (;;) {
            if (position + 1 >= size) return cut;
            if (bytes[position] != 0xFF) {
                ++position;
                continue;
            }
            const unsigned char next = bytes[position + 1];
            if (next == 0x00 || (next >= 0xD0 && next <= 0xD7)) {
                position += 2;
            } else if (next == 0xFF) {
                ++position;
            } else {
                break;
            }
        }
        if (position == scan_start) return damaged("没有图像数据", "there is no image data");
        ++scans;
    }
}

}  // namespace

SkinImageCheck check_skin_image(const unsigned char* bytes, std::size_t size, bool jpeg) {
    if (!bytes) return damaged("无法读取图片", "the picture cannot be read");
    return jpeg ? check_jpeg(bytes, size) : check_png(bytes, size);
}

}  // namespace cxxime
