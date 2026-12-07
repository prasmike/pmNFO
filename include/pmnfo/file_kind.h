#pragma once

#include <cstddef>
#include <cstdint>

namespace pmnfo {

enum class FileKind { text, binary };

// Bytes of a file examined for the control-character ratio and NUL bytes.
constexpr std::size_t file_kind_scan_bytes = 64 * 1024;
// More control bytes than this share (other than tab, LF, CR, FF, ESC and EOF) means binary.
constexpr double file_kind_max_control_share = 0.10;
// The control-byte share is only judged on at least this many bytes: a short NFO or DIZ with a
// few control-code glyphs is text (short binaries are caught by NUL bytes and signatures).
constexpr std::size_t file_kind_min_share_bytes = 512;

// Whether `data` is a text document pmNFO can display or a binary file: binary when it starts
// with a known binary signature (executables, archives, images, audio and chiptune formats),
// has a NUL byte in its first 64 KiB, or (from 512 bytes on) more than 10 % other control bytes
// there. CP437 art
// that uses a few control-code glyphs, ANSI art (ESC) and empty files are text.
FileKind classify_file(const std::uint8_t* data, std::size_t size) noexcept;

} // namespace pmnfo
