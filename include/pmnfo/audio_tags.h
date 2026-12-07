#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace pmnfo {

// Random access to the bytes of a file or buffer: the tag parsers read only the parts they need
// (a large ID3 APIC frame or FLAC PICTURE block is skipped, never loaded).
class ByteSource {
  public:
    ByteSource() = default;
    ByteSource(const ByteSource&) = delete;
    ByteSource& operator=(const ByteSource&) = delete;
    virtual ~ByteSource() = default;
    virtual std::uint64_t size() const noexcept = 0;
    // Reads exactly `n` bytes at `offset` into `out`; false when they are not all available.
    virtual bool
    read(std::uint64_t offset, std::size_t n, std::vector<std::uint8_t>& out) const = 0;
};

// A ByteSource over bytes in memory (not owned; they must outlive the source).
class MemorySource final : public ByteSource {
  public:
    explicit MemorySource(const std::vector<std::uint8_t>& bytes) noexcept : bytes_(bytes) {}
    std::uint64_t size() const noexcept override {
        return bytes_.size();
    }
    bool read(std::uint64_t offset, std::size_t n, std::vector<std::uint8_t>& out) const override;

  private:
    const std::vector<std::uint8_t>& bytes_;
};

// Technical data of the audio stream; 0 / empty = unknown.
struct StreamInfo {
    std::wstring format; // "MP3", "MP2", "Ogg Vorbis", "FLAC", "WAV", "WAV (float)"
    int sample_rate = 0;
    int channels = 0;
    int bitrate_kbps = 0; // MP3: average (VBR) or frame bitrate; Vorbis: nominal
    bool vbr = false;
    int bits = 0; // FLAC and WAV sample depth
    // Length from the file header (MP3 Xing/VBRI frame count or CBR size, FLAC total samples,
    // WAV data size, Ogg last granule); 0 when the header does not give it.
    std::uint64_t duration_ms = 0;
};

// Title, artist and album (empty = not tagged) and the stream data.
struct AudioTags {
    std::wstring title;
    std::wstring artist;
    std::wstring album;
    StreamInfo stream;
};

// Reads the tags and stream data of an MP3, Ogg Vorbis, FLAC or WAV file (by its content; `ext`
// is the upper-case extension, a hint). MP3: ID3v2 (2.2/2.3/2.4), then the Lyrics3v2 extended
// fields (ETT/EAR/EAL, full length), then ID3v1, per field. Malformed or truncated data yields
// empty fields, never an error.
AudioTags read_audio_tags(const ByteSource& source, std::wstring_view ext);

// "MP3 · 320 kbps · 44.1 kHz · Stereo", "FLAC · 24-bit · 96 kHz · Stereo", "WAV · 16-bit ·
// 22.05 kHz · Mono"; empty when the format is unknown.
std::wstring format_line(const StreamInfo& info);

// Text decoders (exposed for tests): ID3 text with its encoding byte (0 ISO-8859-1, 1 UTF-16
// with BOM, 2 UTF-16BE, 3 UTF-8), up to the first terminator; ISO-8859-1; strict UTF-8 (invalid
// bytes become U+FFFD). Control characters are dropped and the result is trimmed.
std::wstring decode_id3_text(std::uint8_t encoding, const std::uint8_t* data, std::size_t size);
std::wstring decode_latin1(const std::uint8_t* data, std::size_t size);
std::wstring decode_utf8_text(const std::uint8_t* data, std::size_t size);
// Text without a declared encoding (ID3v1, Lyrics3, WAV INFO, and ID3v2 "ISO-8859-1" frames,
// which many taggers fill with UTF-8): UTF-8 when the bytes are valid UTF-8 with a multi-byte
// sequence, else ISO-8859-1.
std::wstring decode_legacy_text(const std::uint8_t* data, std::size_t size);

} // namespace pmnfo
