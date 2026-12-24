#include <kumihimo/snapshot/snapshot_bundle.hpp>
#include "../../../src/detail/png_encoder.hpp"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kumihimo {
Result<std::string> encode_png(const CapturedImage& image) { return detail::encode_png(image); }

namespace {

using detail::png::crc32;
using detail::png::distance_base;
using detail::png::distance_extra;
using detail::png::length_base;
using detail::png::length_extra;

// Canonical Huffman table in the counts/symbols form of RFC 1951 section 3.2.2.
struct Huffman {
    std::array<std::uint16_t, 16> count{};
    std::vector<std::uint16_t> symbol;
};

// Returns 0 for a complete code, a positive value for an incomplete one and -1 when oversubscribed.
int build(Huffman& h, const std::uint8_t* lengths, std::size_t n) {
    h.count.fill(0);
    for (std::size_t i = 0; i < n; ++i) ++h.count[lengths[i]];
    if (h.count[0] == n) return 1; // No codes at all.
    int left = 1;
    for (std::size_t len = 1; len < 16; ++len) {
        left = left * 2 - h.count[len];
        if (left < 0) return -1;
    }
    std::array<std::uint16_t, 16> offset{};
    for (std::size_t len = 1; len < 15; ++len) offset[len + 1] = std::uint16_t(offset[len] + h.count[len]);
    h.symbol.assign(n, 0);
    for (std::size_t i = 0; i < n; ++i)
        if (lengths[i]) h.symbol[offset[lengths[i]]++] = std::uint16_t(i);
    return left;
}

class Inflater {
public:
    Inflater(std::string_view data, std::size_t size) : data_(data), size_(size) {}

    // Inflates a zlib stream that must yield exactly `size` bytes.
    std::optional<std::string> run(std::string& error) {
        if (data_.size() < 6) return fail(error, "zlib stream is too short.");
        const unsigned cmf = static_cast<unsigned char>(data_[0]), flags = static_cast<unsigned char>(data_[1]);
        if ((cmf & 0x0f) != 8 || (cmf >> 4) > 7 || ((cmf << 8) | flags) % 31 || (flags & 0x20))
            return fail(error, "Invalid zlib header.");
        at_ = 2;
        for (bool last = false; !last;) {
            last = bits(1) != 0;
            const auto type = bits(2);
            const bool ok = type == 0   ? stored()
                            : type == 1 ? fixed()
                            : type == 2 ? dynamic()
                                        : stop("Reserved block type.");
            if (!ok || broken_) return fail(error, message_.empty() ? "Invalid deflate block." : message_);
        }
        if (bit_) { // The Adler-32 trailer starts on a byte boundary.
            bit_ = 0;
            ++at_;
        }
        if (at_ + 4 != data_.size()) return fail(error, "zlib stream must end with its Adler-32 after the last block.");
        if (out_.size() != size_) return fail(error, "Inflated image data does not match the image size.");
        std::uint32_t a = 1, b = 0;
        for (std::size_t i = 0; i < out_.size();) {
            const std::size_t end = std::min(out_.size(), i + 5552);
            for (; i < end; ++i) {
                a += static_cast<unsigned char>(out_[i]);
                b += a;
            }
            a %= 65521;
            b %= 65521;
        }
        std::uint32_t check = 0;
        for (std::size_t i = 0; i < 4; ++i) check = (check << 8) | static_cast<unsigned char>(data_[at_ + i]);
        if (check != ((b << 16) | a)) return fail(error, "Adler-32 does not match the image data.");
        return std::move(out_);
    }

private:
    static std::optional<std::string> fail(std::string& error, std::string message) {
        error = std::move(message);
        return std::nullopt;
    }
    bool stop(std::string message) {
        if (message_.empty()) message_ = std::move(message);
        broken_ = true;
        return false;
    }
    unsigned bits(unsigned count) {
        unsigned value = 0;
        for (unsigned i = 0; i < count; ++i) {
            if (at_ >= data_.size()) {
                stop("Deflate stream ended early.");
                return 0;
            }
            value |= unsigned((static_cast<unsigned char>(data_[at_]) >> bit_) & 1) << i;
            if (++bit_ == 8) {
                bit_ = 0;
                ++at_;
            }
        }
        return value;
    }
    int decode(const Huffman& h) {
        int code = 0, first = 0, index = 0;
        for (std::size_t len = 1; len < 16; ++len) {
            code |= int(bits(1));
            if (broken_) return -1;
            const int count = h.count[len];
            if (code - count < first) return h.symbol[std::size_t(index + (code - first))];
            index += count;
            first = (first + count) << 1;
            code <<= 1;
        }
        stop("Invalid Huffman code.");
        return -1;
    }
    bool emit(std::size_t count) {
        if (out_.size() + count > size_) return stop("Inflated image data exceeds the image size.");
        return true;
    }
    bool stored() {
        if (bit_) {
            bit_ = 0;
            ++at_;
        }
        if (at_ + 4 > data_.size()) return stop("Stored block header is truncated.");
        const auto byte = [&](std::size_t i) { return unsigned(static_cast<unsigned char>(data_[at_ + i])); };
        const unsigned length = byte(0) | (byte(1) << 8), complement = byte(2) | (byte(3) << 8);
        if (length != (~complement & 0xffffu)) return stop("Stored block length check failed.");
        at_ += 4;
        if (data_.size() - at_ < length) return stop("Stored block is truncated.");
        if (!emit(length)) return false;
        out_.append(data_.substr(at_, length));
        at_ += length;
        return true;
    }
    bool codes(const Huffman& lengths, const Huffman& distances) {
        for (;;) {
            const int symbol = decode(lengths);
            if (symbol < 0) return false;
            if (symbol < 256) {
                if (!emit(1)) return false;
                out_.push_back(char(symbol));
                continue;
            }
            if (symbol == 256) return true;
            const auto l = std::size_t(symbol - 257);
            if (l >= length_base.size()) return stop("Invalid length symbol.");
            const std::size_t length = length_base[l] + bits(length_extra[l]);
            const int d = decode(distances);
            if (d < 0) return false;
            if (std::size_t(d) >= distance_base.size()) return stop("Invalid distance symbol.");
            const std::size_t distance = distance_base[std::size_t(d)] + bits(distance_extra[std::size_t(d)]);
            if (broken_) return false;
            if (distance > out_.size()) return stop("Distance reaches before the image data.");
            if (!emit(length)) return false;
            for (std::size_t i = 0; i < length; ++i) out_.push_back(out_[out_.size() - distance]);
        }
    }
    bool fixed() {
        static const auto tables = [] {
            std::array<std::uint8_t, 318> lengths{};
            for (std::size_t i = 0; i < 288; ++i) lengths[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
            for (std::size_t i = 288; i < 318; ++i) lengths[i] = 5;
            std::pair<Huffman, Huffman> result;
            build(result.first, lengths.data(), 288);
            build(result.second, lengths.data() + 288, 30);
            return result;
        }();
        return codes(tables.first, tables.second);
    }
    bool dynamic() {
        static constexpr std::array<std::uint8_t, 19> order{16, 17, 18, 0, 8,  7, 9,  6, 10, 5,
                                                            11, 4,  12, 3, 13, 2, 14, 1, 15};
        const unsigned nlen = bits(5) + 257, ndist = bits(5) + 1, ncode = bits(4) + 4;
        if (broken_) return false;
        if (nlen > 286 || ndist > 30) return stop("Dynamic block declares too many codes.");
        std::array<std::uint8_t, 316> lengths{};
        for (unsigned i = 0; i < ncode; ++i) lengths[order[i]] = std::uint8_t(bits(3));
        Huffman code_lengths;
        if (broken_ || build(code_lengths, lengths.data(), 19) != 0) return stop("Invalid code length code.");
        lengths.fill(0);
        for (unsigned i = 0; i < nlen + ndist;) {
            const int symbol = decode(code_lengths);
            if (symbol < 0) return false;
            if (symbol < 16) {
                lengths[i++] = std::uint8_t(symbol);
                continue;
            }
            std::uint8_t repeat_value = 0;
            unsigned repeat = 0;
            if (symbol == 16) {
                if (i == 0) return stop("Repeat without a previous code length.");
                repeat_value = lengths[i - 1];
                repeat = 3 + bits(2);
            } else if (symbol == 17) {
                repeat = 3 + bits(3);
            } else {
                repeat = 11 + bits(7);
            }
            if (broken_) return false;
            if (i + repeat > nlen + ndist) return stop("Code lengths exceed the declared count.");
            while (repeat--) lengths[i++] = repeat_value;
        }
        if (lengths[256] == 0) return stop("Dynamic block has no end-of-block code.");
        Huffman literal, distance;
        const int literal_left = build(literal, lengths.data(), nlen);
        if (literal_left < 0 || (literal_left > 0 && nlen - literal.count[0] != 1))
            return stop("Incomplete literal/length code.");
        const int distance_left = build(distance, lengths.data() + nlen, ndist);
        if (distance_left < 0 || (distance_left > 0 && ndist - distance.count[0] > 1))
            return stop("Incomplete distance code.");
        return codes(literal, distance);
    }

    std::string_view data_;
    std::size_t size_;
    std::size_t at_ = 0;
    unsigned bit_ = 0;
    bool broken_ = false;
    std::string message_;
    std::string out_;
};

std::uint32_t read_be32(std::string_view bytes, std::size_t at) {
    std::uint32_t value = 0;
    for (std::size_t i = 0; i < 4; ++i) value = (value << 8) | static_cast<unsigned char>(bytes[at + i]);
    return value;
}

unsigned paeth(unsigned a, unsigned b, unsigned c) {
    const int p = int(a) + int(b) - int(c);
    const int pa = std::abs(p - int(a)), pb = std::abs(p - int(b)), pc = std::abs(p - int(c));
    return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}

} // namespace

Result<CapturedImage> decode_png(std::string_view png) {
    const auto fail = [](std::string message) -> Result<CapturedImage> {
        return {std::nullopt, {{"invalid_png", Severity::error, "", std::move(message)}}};
    };
    if (png.substr(0, 8) != std::string_view("\x89PNG\r\n\x1a\n", 8)) return fail("Missing PNG signature.");
    CapturedImage image;
    std::string idat;
    bool header = false, ended = false, idat_closed = false;
    for (std::size_t at = 8; at < png.size();) {
        if (ended) return fail("Data follows the IEND chunk.");
        if (png.size() - at < 12) return fail("Truncated PNG chunk.");
        const auto length = read_be32(png, at);
        if (length > 0x7fffffffu || png.size() - at - 12 < length) return fail("Truncated PNG chunk.");
        const auto type = png.substr(at + 4, 4);
        const auto data = png.substr(at + 8, length);
        const auto crc = crc32(reinterpret_cast<const std::uint8_t*>(png.data() + at + 4), std::size_t(length) + 4);
        if (crc != read_be32(png, at + 8 + length)) return fail("CRC mismatch in chunk " + std::string(type) + ".");
        at += 12 + std::size_t(length);
        if (!header && type != "IHDR") return fail("The first chunk must be IHDR.");
        if (!idat.empty() && type != "IDAT") idat_closed = true;
        if (type == "IHDR") {
            if (header || length != 13) return fail("Invalid IHDR chunk.");
            header = true;
            image.extent = {read_be32(data, 0), read_be32(data, 4)};
            if (data.substr(8) != std::string_view("\x08\x06\x00\x00\x00", 5))
                return fail("Only 8-bit RGBA PNG without interlacing is supported.");
            if (!image.extent.width || !image.extent.height || image.extent.width > max_png_dimension ||
                image.extent.height > max_png_dimension ||
                std::uint64_t(image.extent.width) * image.extent.height * 4 > max_png_pixel_bytes)
                return fail("PNG extent is empty or exceeds the decoding bound.");
        } else if (type == "IDAT") {
            if (idat_closed) return fail("IDAT chunks must be consecutive.");
            idat.append(data);
        } else if (type == "IEND") {
            ended = true;
        } else if ((static_cast<unsigned char>(type[0]) & 0x20) == 0 && type != "PLTE") {
            return fail("Unsupported critical chunk " + std::string(type) + ".");
        }
    }
    if (!ended) return fail("Missing IEND chunk.");
    if (idat.empty()) return fail("Missing IDAT chunk.");
    const std::size_t row = std::size_t(image.extent.width) * 4;
    std::string error;
    auto raw = Inflater(idat, (row + 1) * image.extent.height).run(error);
    if (!raw) return fail(error);
    image.pixels.resize(row * image.extent.height);
    for (std::uint32_t y = 0; y < image.extent.height; ++y) {
        const auto filter = static_cast<unsigned char>((*raw)[y * (row + 1)]);
        if (filter > 4) return fail("Invalid filter type on row " + std::to_string(y) + ".");
        const auto* in = reinterpret_cast<const std::uint8_t*>(raw->data() + y * (row + 1) + 1);
        auto* out = image.pixels.data() + y * row;
        const auto* above = y ? out - row : nullptr;
        for (std::size_t x = 0; x < row; ++x) {
            const unsigned a = x >= 4 ? out[x - 4] : 0, b = above ? above[x] : 0,
                           c = above && x >= 4 ? above[x - 4] : 0;
            const unsigned predictor = filter == 0   ? 0
                                       : filter == 1 ? a
                                       : filter == 2 ? b
                                       : filter == 3 ? (a + b) / 2
                                                     : paeth(a, b, c);
            out[x] = std::uint8_t(in[x] + predictor);
        }
    }
    return {std::move(image), {}};
}

} // namespace kumihimo
