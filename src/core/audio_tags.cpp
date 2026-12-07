#include "pmnfo/audio_tags.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <optional>

namespace pmnfo {

namespace {

constexpr std::uint64_t max_id3_tag_bytes = 16U * 1024U * 1024U;
constexpr std::size_t max_text_frame_bytes = 64U * 1024U;
constexpr std::size_t mp3_sync_search_bytes = 64U * 1024U;
constexpr std::size_t ogg_header_bytes = 1024U * 1024U;
constexpr std::size_t ogg_tail_bytes = 72U * 1024U; // more than the largest Ogg page (65307 B)
constexpr int max_flac_blocks = 128;
constexpr int max_wav_chunks = 256;
constexpr std::size_t id3v1_size = 128;

// ---------------------------------------------------------------- text

void append_codepoint(std::wstring& out, char32_t cp) {
    if (cp < 0x20 || cp == 0x7F || (cp >= 0x80 && cp < 0xA0)) {
        return; // control characters
    }
    if (sizeof(wchar_t) == 2 && cp > 0xFFFF) {
        const char32_t v = cp - 0x10000;
        out.push_back(static_cast<wchar_t>(0xD800 + (v >> 10)));
        out.push_back(static_cast<wchar_t>(0xDC00 + (v & 0x3FF)));
        return;
    }
    out.push_back(static_cast<wchar_t>(cp));
}

std::wstring trimmed(std::wstring s) {
    const auto blank = [](wchar_t c) { return c == L' ' || c == L'\t'; };
    while (!s.empty() && blank(s.back())) {
        s.pop_back();
    }
    std::size_t i = 0;
    while (i < s.size() && blank(s[i])) {
        ++i;
    }
    return s.substr(i);
}

// Length of `data` up to the first terminator of `unit` zero bytes (aligned for UTF-16).
std::size_t until_terminator(const std::uint8_t* data, std::size_t size, std::size_t unit) {
    for (std::size_t i = 0; i + unit <= size; i += unit) {
        if (data[i] == 0 && (unit == 1 || data[i + 1] == 0)) {
            return i;
        }
    }
    return size - size % unit;
}

std::wstring decode_utf16(const std::uint8_t* data, std::size_t size, bool big_endian) {
    std::wstring out;
    for (std::size_t i = 0; i + 1 < size; i += 2) {
        const auto unit = static_cast<char32_t>(big_endian ? (data[i] << 8) | data[i + 1]
                                                           : data[i] | (data[i + 1] << 8));
        if (unit >= 0xD800 && unit <= 0xDBFF && i + 3 < size) {
            const auto low = static_cast<char32_t>(big_endian ? (data[i + 2] << 8) | data[i + 3]
                                                              : data[i + 2] | (data[i + 3] << 8));
            if (low >= 0xDC00 && low <= 0xDFFF) {
                append_codepoint(out, 0x10000 + ((unit - 0xD800) << 10) + (low - 0xDC00));
                i += 2;
                continue;
            }
        }
        append_codepoint(out, (unit >= 0xD800 && unit <= 0xDFFF) ? 0xFFFD : unit);
    }
    return trimmed(out);
}

std::uint32_t be32(const std::uint8_t* p) noexcept {
    return (static_cast<std::uint32_t>(p[0]) << 24) | (static_cast<std::uint32_t>(p[1]) << 16) |
           (static_cast<std::uint32_t>(p[2]) << 8) | p[3];
}

std::uint32_t le32(const std::uint8_t* p) noexcept {
    return (static_cast<std::uint32_t>(p[3]) << 24) | (static_cast<std::uint32_t>(p[2]) << 16) |
           (static_cast<std::uint32_t>(p[1]) << 8) | p[0];
}

std::uint32_t syncsafe32(const std::uint8_t* p) noexcept {
    return (static_cast<std::uint32_t>(p[0] & 0x7F) << 21) |
           (static_cast<std::uint32_t>(p[1] & 0x7F) << 14) |
           (static_cast<std::uint32_t>(p[2] & 0x7F) << 7) | (p[3] & 0x7F);
}

// Removes the ID3 unsynchronisation (every 0xFF 0x00 becomes 0xFF).
std::vector<std::uint8_t> deunsync(const std::uint8_t* data, std::size_t size) {
    std::vector<std::uint8_t> out;
    out.reserve(size);
    for (std::size_t i = 0; i < size; ++i) {
        out.push_back(data[i]);
        if (data[i] == 0xFF && i + 1 < size && data[i + 1] == 0x00) {
            ++i;
        }
    }
    return out;
}

void keep_first(std::wstring& field, const std::wstring& value) {
    if (field.empty()) {
        field = value;
    }
}

} // namespace

bool MemorySource::read(std::uint64_t offset, std::size_t n, std::vector<std::uint8_t>& out) const {
    if (offset > bytes_.size() || n > bytes_.size() - offset) {
        return false;
    }
    const auto begin = bytes_.begin() + static_cast<std::ptrdiff_t>(offset);
    out.assign(begin, begin + static_cast<std::ptrdiff_t>(n));
    return true;
}

std::wstring decode_latin1(const std::uint8_t* data, std::size_t size) {
    std::wstring out;
    for (std::size_t i = 0; i < until_terminator(data, size, 1); ++i) {
        append_codepoint(out, data[i]);
    }
    return trimmed(out);
}

std::wstring decode_utf8_text(const std::uint8_t* data, std::size_t size) {
    std::wstring out;
    std::size_t i = 0;
    while (i < size && data[i] != 0) {
        const std::uint8_t b = data[i];
        const std::size_t len = b < 0x80           ? 1
                                : (b >> 5) == 0x6  ? 2
                                : (b >> 4) == 0xE  ? 3
                                : (b >> 3) == 0x1E ? 4
                                                   : 0;
        bool ok = len != 0 && i + len <= size;
        char32_t cp = len == 1 ? b : static_cast<char32_t>(b & (0xFF >> (len + 1)));
        for (std::size_t k = 1; ok && k < len; ++k) {
            ok = (data[i + k] & 0xC0) == 0x80;
            cp = (cp << 6) | (data[i + k] & 0x3F);
        }
        const bool minimal = len < 2 || cp >= (len == 2 ? 0x80U : len == 3 ? 0x800U : 0x10000U);
        ok = ok && minimal && cp <= 0x10FFFF && !(cp >= 0xD800 && cp <= 0xDFFF);
        append_codepoint(out, ok ? cp : 0xFFFD);
        i += ok ? len : 1;
    }
    return trimmed(out);
}

namespace {

// True when the bytes up to the first NUL are valid UTF-8 and contain a multi-byte sequence.
bool looks_like_utf8(const std::uint8_t* data, std::size_t size) noexcept {
    bool multibyte = false;
    std::size_t i = 0;
    while (i < size && data[i] != 0) {
        const std::uint8_t b = data[i];
        const std::size_t len = b < 0x80           ? 1
                                : (b >> 5) == 0x6  ? 2
                                : (b >> 4) == 0xE  ? 3
                                : (b >> 3) == 0x1E ? 4
                                                   : 0;
        if (len == 0 || i + len > size) {
            return false;
        }
        for (std::size_t k = 1; k < len; ++k) {
            if ((data[i + k] & 0xC0) != 0x80) {
                return false;
            }
        }
        multibyte = multibyte || len > 1;
        i += len;
    }
    return multibyte;
}

} // namespace

std::wstring decode_legacy_text(const std::uint8_t* data, std::size_t size) {
    return looks_like_utf8(data, size) ? decode_utf8_text(data, size) : decode_latin1(data, size);
}

std::wstring decode_id3_text(std::uint8_t encoding, const std::uint8_t* data, std::size_t size) {
    switch (encoding) {
    case 1: { // UTF-16 with BOM (little-endian without one)
        const bool has_bom = size >= 2 && ((data[0] == 0xFF && data[1] == 0xFE) ||
                                           (data[0] == 0xFE && data[1] == 0xFF));
        const bool be = has_bom && data[0] == 0xFE;
        const std::uint8_t* p = data + (has_bom ? 2 : 0);
        const std::size_t n = size - (has_bom ? 2 : 0);
        return decode_utf16(p, until_terminator(p, n, 2), be);
    }
    case 2:
        return decode_utf16(data, until_terminator(data, size, 2), true);
    case 3:
        return decode_utf8_text(data, size);
    default: // declared ISO-8859-1, but many taggers write UTF-8 here
        return decode_legacy_text(data, size);
    }
}

namespace {

// ---------------------------------------------------------------- ID3v2

struct Id3Header {
    int version = 0;        // 2, 3 or 4
    std::uint8_t flags = 0; // 0x80 unsynchronisation, 0x40 extended header, 0x10 footer
    std::uint64_t size = 0; // tag body bytes after the 10-byte header
};

std::optional<Id3Header> read_id3_header(const ByteSource& src) {
    std::vector<std::uint8_t> h;
    if (!src.read(0, 10, h) || std::memcmp(h.data(), "ID3", 3) != 0 || h[3] < 2 || h[3] > 4 ||
        (h[6] | h[7] | h[8] | h[9]) & 0x80) {
        return std::nullopt;
    }
    Id3Header out;
    out.version = h[3];
    out.flags = h[5];
    out.size = std::min<std::uint64_t>(syncsafe32(h.data() + 6), max_id3_tag_bytes);
    if (out.size > src.size() - 10) {
        out.size = src.size() - 10; // truncated tag: parse what is there
    }
    return out;
}

bool frame_id_char(std::uint8_t c) noexcept {
    return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

// Which field a text frame fills: 0 title, 1 artist, 2 album, -1 none.
int id3_field(const std::uint8_t* id, int version) noexcept {
    if (version == 2) {
        return std::memcmp(id, "TT2", 3) == 0   ? 0
               : std::memcmp(id, "TP1", 3) == 0 ? 1
               : std::memcmp(id, "TAL", 3) == 0 ? 2
                                                : -1;
    }
    return std::memcmp(id, "TIT2", 4) == 0   ? 0
           : std::memcmp(id, "TPE1", 4) == 0 ? 1
           : std::memcmp(id, "TALB", 4) == 0 ? 2
                                             : -1;
}

void set_field(AudioTags& tags, int field, const std::wstring& value) {
    std::wstring* const target[3] = {&tags.title, &tags.artist, &tags.album};
    if (field >= 0 && field < 3 && !value.empty()) {
        keep_first(*target[field], value);
    }
}

// Size of a v2.4 frame: syncsafe, unless that does not reach a valid next frame while the
// plain 32-bit reading does (some writers put plain sizes into v2.4 tags).
std::uint32_t v24_frame_size(const std::vector<std::uint8_t>& body, std::size_t pos) {
    const std::uint32_t safe = syncsafe32(body.data() + pos + 4);
    const std::uint32_t plain = be32(body.data() + pos + 4);
    const auto valid_next = [&](std::uint64_t size) {
        const std::uint64_t next = pos + 10 + size;
        return next == body.size() ||
               (next + 4 <= body.size() &&
                (body[next] == 0 ||
                 std::all_of(body.begin() + static_cast<std::ptrdiff_t>(next),
                             body.begin() + static_cast<std::ptrdiff_t>(next + 4),
                             frame_id_char)));
    };
    return (!valid_next(safe) && plain != safe && valid_next(plain)) ? plain : safe;
}

void parse_id3_text_frame(
    AudioTags& tags, int field, std::vector<std::uint8_t> data, std::uint16_t flags, int version) {
    if (version == 4) {
        if ((flags & 0x000C) != 0) {
            return; // compressed or encrypted
        }
        if ((flags & 0x0002) != 0) {
            data = deunsync(data.data(), data.size());
        }
        if ((flags & 0x0001) != 0) {
            data.erase(data.begin(),
                       data.begin() +
                           std::min<std::ptrdiff_t>(4, static_cast<std::ptrdiff_t>(data.size())));
        }
    }
    if (data.size() >= 2) {
        set_field(tags, field, decode_id3_text(data[0], data.data() + 1, data.size() - 1));
    }
}

// Walks the frames of an ID3v2 tag body (after unsynchronisation and the extended header).
void parse_id3_frames(AudioTags& tags, const std::vector<std::uint8_t>& body, int version) {
    const std::size_t header = version == 2 ? 6 : 10;
    std::size_t pos = 0;
    while (pos + header <= body.size() && frame_id_char(body[pos])) {
        std::uint32_t size = 0;
        std::uint16_t flags = 0;
        if (version == 2) {
            size = (static_cast<std::uint32_t>(body[pos + 3]) << 16) | (body[pos + 4] << 8) |
                   body[pos + 5];
        } else {
            size = version == 4 ? v24_frame_size(body, pos) : be32(body.data() + pos + 4);
            flags = static_cast<std::uint16_t>((body[pos + 8] << 8) | body[pos + 9]);
        }
        if (size > body.size() - pos - header) {
            return; // truncated frame
        }
        const int field = id3_field(body.data() + pos, version);
        if (field >= 0 && size <= max_text_frame_bytes) {
            const auto first = body.begin() + static_cast<std::ptrdiff_t>(pos + header);
            parse_id3_text_frame(
                tags, field, std::vector<std::uint8_t>(first, first + size), flags, version);
        }
        pos += header + size;
    }
}

// Reads an ID3v2 tag; returns the offset where the audio starts (0 without a tag).
std::uint64_t read_id3v2(const ByteSource& src, AudioTags& tags) {
    const std::optional<Id3Header> h = read_id3_header(src);
    if (!h) {
        return 0;
    }
    std::vector<std::uint8_t> body;
    if (!src.read(10, static_cast<std::size_t>(h->size), body)) {
        return 0;
    }
    if (h->version < 4 && (h->flags & 0x80) != 0) {
        body = deunsync(body.data(), body.size());
    }
    if ((h->flags & 0x40) != 0 && body.size() >= 4) {
        const std::uint64_t ext =
            h->version == 4 ? syncsafe32(body.data()) : be32(body.data()) + 4U;
        body.erase(body.begin(),
                   body.begin() +
                       static_cast<std::ptrdiff_t>(std::min<std::uint64_t>(ext, body.size())));
    }
    parse_id3_frames(tags, body, h->version);
    return 10 + h->size + (((h->flags & 0x10) != 0 && h->version == 4) ? 10U : 0U);
}

// ---------------------------------------------------------------- ID3v1 and Lyrics3v2

// The ETT/EAR/EAL fields of a Lyrics3v2 block ending at `end`; returns the block start.
std::optional<std::uint64_t>
read_lyrics3v2(const ByteSource& src, std::uint64_t end, AudioTags& out) {
    std::vector<std::uint8_t> tail;
    if (end < 15 + 11 || !src.read(end - 15, 15, tail) ||
        std::memcmp(tail.data() + 6, "LYRICS200", 9) != 0 ||
        !std::all_of(
            tail.begin(), tail.begin() + 6, [](std::uint8_t c) { return c >= '0' && c <= '9'; })) {
        return std::nullopt;
    }
    std::uint64_t size = 0;
    for (int i = 0; i < 6; ++i) {
        size = size * 10 + (tail[static_cast<std::size_t>(i)] - '0');
    }
    std::vector<std::uint8_t> block;
    if (size < 11 || size > end - 15 ||
        !src.read(end - 15 - size, static_cast<std::size_t>(size), block) ||
        std::memcmp(block.data(), "LYRICSBEGIN", 11) != 0) {
        return std::nullopt;
    }
    AudioTags found;
    std::size_t pos = 11;
    while (pos + 8 <= block.size()) {
        std::size_t len = 0;
        for (std::size_t k = 3; k < 8; ++k) {
            if (block[pos + k] < '0' || block[pos + k] > '9') {
                return std::nullopt; // inconsistent block
            }
            len = len * 10 + (block[pos + k] - '0');
        }
        if (len > block.size() - pos - 8) {
            return std::nullopt;
        }
        const std::uint8_t* value = block.data() + pos + 8;
        const int field = std::memcmp(block.data() + pos, "ETT", 3) == 0   ? 0
                          : std::memcmp(block.data() + pos, "EAR", 3) == 0 ? 1
                          : std::memcmp(block.data() + pos, "EAL", 3) == 0 ? 2
                                                                           : -1;
        set_field(found, field, decode_legacy_text(value, len));
        pos += 8 + len;
    }
    set_field(out, 0, found.title);
    set_field(out, 1, found.artist);
    set_field(out, 2, found.album);
    return end - 15 - size;
}

// ID3v1 at the end, completed beforehand by a Lyrics3v2 block (its fields are not cut to 30
// characters, so they come first). Returns where the trailing tags start.
std::uint64_t read_tail_tags(const ByteSource& src, AudioTags& tags) {
    const std::uint64_t size = src.size();
    std::vector<std::uint8_t> v1;
    const bool has_v1 = size >= id3v1_size && src.read(size - id3v1_size, id3v1_size, v1) &&
                        std::memcmp(v1.data(), "TAG", 3) == 0;
    const std::uint64_t v1_start = has_v1 ? size - id3v1_size : size;
    const std::uint64_t start = read_lyrics3v2(src, v1_start, tags).value_or(v1_start);
    if (has_v1) {
        set_field(tags, 0, decode_legacy_text(v1.data() + 3, 30));
        set_field(tags, 1, decode_legacy_text(v1.data() + 33, 30));
        set_field(tags, 2, decode_legacy_text(v1.data() + 63, 30));
    }
    return start;
}

// ---------------------------------------------------------------- MP3 stream

struct MpegFrame {
    int version = 0; // 1, 2 or 25 (MPEG 2.5)
    int layer = 0;
    int bitrate_kbps = 0;
    int sample_rate = 0;
    int channels = 0;
};

std::optional<MpegFrame> parse_mpeg_header(const std::uint8_t* h) {
    static constexpr std::array<std::array<int, 16>, 5> rates = {
        {{0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448, 0}, // V1 L1
         {0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384, 0},    // V1 L2
         {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0},     // V1 L3
         {0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256, 0},    // V2 L1
         {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0}}};       // V2 L2/L3
    if (h[0] != 0xFF || (h[1] & 0xE0) != 0xE0) {
        return std::nullopt;
    }
    const int ver_bits = (h[1] >> 3) & 3;
    const int layer_bits = (h[1] >> 1) & 3;
    const int rate_idx = (h[2] >> 4) & 0xF;
    const int sr_idx = (h[2] >> 2) & 3;
    if (ver_bits == 1 || layer_bits == 0 || rate_idx == 0 || rate_idx == 15 || sr_idx == 3) {
        return std::nullopt;
    }
    MpegFrame f;
    f.version = ver_bits == 3 ? 1 : ver_bits == 2 ? 2 : 25;
    f.layer = 4 - layer_bits;
    const std::size_t table =
        f.version == 1 ? static_cast<std::size_t>(f.layer - 1) : (f.layer == 1 ? 3U : 4U);
    f.bitrate_kbps = rates[table][static_cast<std::size_t>(rate_idx)];
    static constexpr std::array<int, 3> base = {44100, 48000, 32000};
    f.sample_rate = base[static_cast<std::size_t>(sr_idx)] / (f.version == 1   ? 1
                                                              : f.version == 2 ? 2
                                                                               : 4);
    f.channels = ((h[3] >> 6) & 3) == 3 ? 1 : 2;
    return f;
}

// Frame count from a Xing/Info or VBRI header in the first frame; `vbr` is false for "Info".
std::optional<std::uint32_t>
mpeg_frame_count(const std::uint8_t* frame, std::size_t avail, const MpegFrame& f, bool& vbr) {
    const std::size_t side =
        f.version == 1 ? (f.channels == 1 ? 17 : 32) : (f.channels == 1 ? 9 : 17);
    const std::size_t x = 4 + side;
    if (x + 12 <= avail &&
        (std::memcmp(frame + x, "Xing", 4) == 0 || std::memcmp(frame + x, "Info", 4) == 0)) {
        vbr = std::memcmp(frame + x, "Xing", 4) == 0;
        if ((be32(frame + x + 4) & 1U) != 0) {
            return be32(frame + x + 8);
        }
        return std::nullopt;
    }
    if (36 + 18 <= avail && std::memcmp(frame + 36, "VBRI", 4) == 0) {
        vbr = true;
        return be32(frame + 36 + 14);
    }
    return std::nullopt;
}

void read_mp3_stream(const ByteSource& src,
                     std::uint64_t audio_start,
                     std::uint64_t audio_end,
                     StreamInfo& out) {
    std::vector<std::uint8_t> buf;
    const std::size_t n = static_cast<std::size_t>(std::min<std::uint64_t>(
        mp3_sync_search_bytes, audio_end > audio_start ? audio_end - audio_start : 0));
    if (n < 4 || !src.read(audio_start, n, buf)) {
        return;
    }
    for (std::size_t i = 0; i + 4 <= buf.size(); ++i) {
        const std::optional<MpegFrame> f = parse_mpeg_header(buf.data() + i);
        if (!f) {
            continue;
        }
        out.format = f->layer == 3 ? L"MP3" : f->layer == 2 ? L"MP2" : L"MP1";
        out.sample_rate = f->sample_rate;
        out.channels = f->channels;
        out.bitrate_kbps = f->bitrate_kbps;
        bool vbr = false;
        const std::optional<std::uint32_t> frames =
            mpeg_frame_count(buf.data() + i, buf.size() - i, *f, vbr);
        const int spf = f->layer == 1 ? 384 : (f->layer == 2 || f->version == 1) ? 1152 : 576;
        const std::uint64_t audio_bytes = audio_end - audio_start - i;
        if (frames && *frames > 0) { // Xing/Info/VBRI: exact frame count
            out.duration_ms = static_cast<std::uint64_t>(*frames) *
                              static_cast<std::uint64_t>(spf) * 1000U /
                              static_cast<std::uint64_t>(f->sample_rate);
        } else if (f->bitrate_kbps > 0) { // CBR: bits / (kbit per ms)
            out.duration_ms = audio_bytes * 8U / static_cast<std::uint64_t>(f->bitrate_kbps);
        }
        if (frames && *frames > 0 && vbr) {
            const double seconds = static_cast<double>(*frames) * spf / f->sample_rate;
            out.bitrate_kbps =
                static_cast<int>(static_cast<double>(audio_bytes) * 8.0 / seconds / 1000.0 + 0.5);
            out.vbr = true;
        }
        return;
    }
}

// ---------------------------------------------------------------- Vorbis comments

void parse_vorbis_comments(const std::uint8_t* p, std::size_t size, AudioTags& tags) {
    if (size < 8) {
        return;
    }
    const std::size_t vendor = le32(p);
    if (vendor > size - 8) {
        return;
    }
    std::size_t pos = 4 + vendor;
    const std::uint32_t count = le32(p + pos);
    pos += 4;
    for (std::uint32_t c = 0; c < count && pos + 4 <= size; ++c) {
        const std::size_t len = le32(p + pos);
        pos += 4;
        if (len > size - pos) {
            return;
        }
        const std::uint8_t* entry = p + pos;
        const std::uint8_t* eq = static_cast<const std::uint8_t*>(std::memchr(entry, '=', len));
        if (eq != nullptr) {
            std::string key(reinterpret_cast<const char*>(entry),
                            static_cast<std::size_t>(eq - entry));
            std::transform(key.begin(), key.end(), key.begin(), [](char ch) {
                return static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
            });
            const int field = key == "TITLE" ? 0 : key == "ARTIST" ? 1 : key == "ALBUM" ? 2 : -1;
            set_field(tags,
                      field,
                      decode_utf8_text(eq + 1, len - static_cast<std::size_t>(eq + 1 - entry)));
        }
        pos += len;
    }
}

// ---------------------------------------------------------------- Ogg Vorbis

// The first `want` packets of the first logical stream, assembled across pages.
std::vector<std::vector<std::uint8_t>> ogg_packets(const std::vector<std::uint8_t>& data,
                                                   std::size_t want) {
    std::vector<std::vector<std::uint8_t>> packets;
    std::vector<std::uint8_t> current;
    std::size_t pos = 0;
    std::uint32_t serial = 0;
    bool first = true;
    while (pos + 27 <= data.size() && packets.size() < want &&
           std::memcmp(data.data() + pos, "OggS", 4) == 0) {
        const std::size_t segments = data[pos + 26];
        const std::uint32_t page_serial = le32(data.data() + pos + 14);
        std::size_t body = pos + 27 + segments;
        if (body > data.size()) {
            break;
        }
        const bool mine = first || page_serial == serial;
        serial = first ? page_serial : serial;
        first = false;
        for (std::size_t s = 0; s < segments && packets.size() < want; ++s) {
            const std::size_t lace = data[pos + 27 + s];
            if (body + lace > data.size()) {
                return packets;
            }
            if (mine) {
                current.insert(current.end(),
                               data.begin() + static_cast<std::ptrdiff_t>(body),
                               data.begin() + static_cast<std::ptrdiff_t>(body + lace));
                if (lace < 255) {
                    packets.push_back(std::move(current));
                    current.clear();
                }
            }
            body += lace;
        }
        pos = body;
    }
    return packets;
}

// Granule position of the last page of stream `serial` in the final `ogg_tail_bytes` of the file
// (the sample count at the end of the stream); 0 when none is found.
std::uint64_t ogg_last_granule(const ByteSource& src, std::uint32_t serial) {
    const std::uint64_t size = src.size();
    const std::uint64_t from = size > ogg_tail_bytes ? size - ogg_tail_bytes : 0;
    std::vector<std::uint8_t> tail;
    if (!src.read(from, static_cast<std::size_t>(size - from), tail) || tail.size() < 27) {
        return 0;
    }
    for (std::size_t i = tail.size() - 27 + 1; i-- > 0;) {
        if (std::memcmp(tail.data() + i, "OggS", 4) != 0 || le32(tail.data() + i + 14) != serial) {
            continue;
        }
        const std::uint64_t granule =
            static_cast<std::uint64_t>(le32(tail.data() + i + 6)) |
            (static_cast<std::uint64_t>(le32(tail.data() + i + 10)) << 32U);
        if (granule != ~std::uint64_t{0}) { // -1: no packet ends on this page
            return granule;
        }
    }
    return 0;
}

void read_ogg(const ByteSource& src, AudioTags& tags) {
    std::vector<std::uint8_t> data;
    const std::size_t n =
        static_cast<std::size_t>(std::min<std::uint64_t>(ogg_header_bytes, src.size()));
    if (!src.read(0, n, data)) {
        return;
    }
    const auto packets = ogg_packets(data, 2);
    if (!packets.empty() && packets[0].size() >= 30 &&
        std::memcmp(packets[0].data(), "\x01vorbis", 7) == 0) {
        tags.stream.format = L"Ogg Vorbis";
        tags.stream.channels = packets[0][11];
        tags.stream.sample_rate = static_cast<int>(le32(packets[0].data() + 12));
        const auto nominal = static_cast<std::int32_t>(le32(packets[0].data() + 20));
        tags.stream.bitrate_kbps = nominal > 0 ? (nominal + 500) / 1000 : 0;
        const std::uint64_t granule = ogg_last_granule(src, le32(data.data() + 14));
        if (tags.stream.sample_rate > 0 && granule > 0) {
            tags.stream.duration_ms =
                granule * 1000U / static_cast<std::uint64_t>(tags.stream.sample_rate);
        }
    }
    if (packets.size() >= 2 && packets[1].size() > 7 &&
        std::memcmp(packets[1].data(), "\x03vorbis", 7) == 0) {
        parse_vorbis_comments(packets[1].data() + 7, packets[1].size() - 7, tags);
    }
}

// ---------------------------------------------------------------- FLAC

void read_flac(const ByteSource& src, AudioTags& tags) {
    std::uint64_t pos = 4;
    std::vector<std::uint8_t> h;
    for (int b = 0; b < max_flac_blocks && src.read(pos, 4, h); ++b) {
        const bool last = (h[0] & 0x80) != 0;
        const int type = h[0] & 0x7F;
        const std::size_t len = (static_cast<std::size_t>(h[1]) << 16) | (h[2] << 8) | h[3];
        std::vector<std::uint8_t> block;
        if (type == 0 && len >= 18 && src.read(pos + 4, 18, block)) {
            tags.stream.format = L"FLAC";
            tags.stream.sample_rate =
                static_cast<int>((static_cast<std::uint32_t>(block[10]) << 12) | (block[11] << 4) |
                                 (block[12] >> 4));
            tags.stream.channels = ((block[12] >> 1) & 7) + 1;
            tags.stream.bits = (((block[12] & 1) << 4) | (block[13] >> 4)) + 1;
            const std::uint64_t samples =
                (static_cast<std::uint64_t>(block[13] & 0x0F) << 32U) | be32(block.data() + 14);
            if (tags.stream.sample_rate > 0) {
                tags.stream.duration_ms =
                    samples * 1000U / static_cast<std::uint64_t>(tags.stream.sample_rate);
            }
        } else if (type == 4 && len <= max_text_frame_bytes * 16 && src.read(pos + 4, len, block)) {
            parse_vorbis_comments(block.data(), block.size(), tags);
        }
        pos += 4 + len; // other blocks (PICTURE, SEEKTABLE and the rest) are skipped, not read
        if (last) {
            return;
        }
    }
}

// ---------------------------------------------------------------- WAV

void read_wav_info(const std::vector<std::uint8_t>& list, AudioTags& tags) {
    std::size_t pos = 4; // after "INFO"
    while (pos + 8 <= list.size()) {
        const std::size_t len = le32(list.data() + pos + 4);
        if (len > list.size() - pos - 8) {
            return;
        }
        const std::uint8_t* id = list.data() + pos;
        const int field = std::memcmp(id, "INAM", 4) == 0   ? 0
                          : std::memcmp(id, "IART", 4) == 0 ? 1
                          : std::memcmp(id, "IPRD", 4) == 0 ? 2
                                                            : -1;
        set_field(tags, field, decode_legacy_text(list.data() + pos + 8, len));
        pos += 8 + len + (len & 1);
    }
}

void read_wav(const ByteSource& src, AudioTags& tags) {
    std::uint64_t pos = 12;
    std::uint64_t data_bytes = 0;
    unsigned block_align = 0;
    std::vector<std::uint8_t> h;
    for (int c = 0; c < max_wav_chunks && src.read(pos, 8, h); ++c) {
        const std::uint32_t len = le32(h.data() + 4);
        std::vector<std::uint8_t> body;
        if (std::memcmp(h.data(), "fmt ", 4) == 0 && len >= 16 && src.read(pos + 8, 16, body)) {
            const unsigned format = body[0] | (body[1] << 8);
            tags.stream.format = format == 3 ? L"WAV (float)" : L"WAV";
            tags.stream.channels = body[2] | (body[3] << 8);
            tags.stream.sample_rate = static_cast<int>(le32(body.data() + 4));
            tags.stream.bits = body[14] | (body[15] << 8);
            block_align = body[12] | (body[13] << 8);
        } else if (std::memcmp(h.data(), "data", 4) == 0) {
            // A streamed or truncated file may state more than it holds.
            data_bytes =
                std::min<std::uint64_t>(len, src.size() > pos + 8 ? src.size() - pos - 8 : 0);
        } else if (std::memcmp(h.data(), "LIST", 4) == 0 && len >= 4 &&
                   len <= max_text_frame_bytes && src.read(pos + 8, len, body) &&
                   std::memcmp(body.data(), "INFO", 4) == 0) {
            read_wav_info(body, tags);
        }
        pos += 8 + len + (len & 1U);
    }
    if (block_align > 0 && tags.stream.sample_rate > 0) {
        tags.stream.duration_ms = data_bytes * 1000U /
                                  (static_cast<std::uint64_t>(block_align) *
                                   static_cast<std::uint64_t>(tags.stream.sample_rate));
    }
}

std::wstring khz(int rate) {
    const int tenths = rate / 10;
    std::wstring s = std::to_wstring(tenths / 100);
    const int frac = tenths % 100;
    if (frac != 0) {
        s += L'.' + std::to_wstring(frac / 10);
        if (frac % 10 != 0) {
            s += std::to_wstring(frac % 10);
        }
    }
    return s + L" kHz";
}

} // namespace

AudioTags read_audio_tags(const ByteSource& source, std::wstring_view ext) {
    AudioTags tags;
    std::vector<std::uint8_t> magic;
    if (!source.read(0, std::min<std::uint64_t>(12, source.size()), magic) || magic.size() < 4) {
        return tags;
    }
    if (std::memcmp(magic.data(), "OggS", 4) == 0) {
        read_ogg(source, tags);
    } else if (std::memcmp(magic.data(), "fLaC", 4) == 0) {
        read_flac(source, tags);
    } else if (magic.size() >= 12 && std::memcmp(magic.data(), "RIFF", 4) == 0 &&
               std::memcmp(magic.data() + 8, "WAVE", 4) == 0) {
        read_wav(source, tags);
    } else if (ext == L"MP3" || ext == L"MP2" || std::memcmp(magic.data(), "ID3", 3) == 0 ||
               parse_mpeg_header(magic.data())) {
        const std::uint64_t start = read_id3v2(source, tags);
        const std::uint64_t end = read_tail_tags(source, tags);
        read_mp3_stream(source, start, end, tags.stream);
    }
    return tags;
}

std::wstring format_line(const StreamInfo& info) {
    if (info.format.empty()) {
        return std::wstring();
    }
    std::wstring line = info.format;
    if (info.bitrate_kbps > 0) {
        line += info.vbr ? L" · ~" + std::to_wstring(info.bitrate_kbps) + L" kbps (VBR)"
                         : L" · " + std::to_wstring(info.bitrate_kbps) + L" kbps";
    } else if (info.bits > 0) {
        line += L" · " + std::to_wstring(info.bits) + L"-bit";
    }
    if (info.sample_rate > 0) {
        line += L" · " + khz(info.sample_rate);
    }
    if (info.channels > 0) {
        line += L" · " + (info.channels == 1   ? std::wstring(L"Mono")
                          : info.channels == 2 ? std::wstring(L"Stereo")
                                               : std::to_wstring(info.channels) + L" ch");
    }
    return line;
}

} // namespace pmnfo
