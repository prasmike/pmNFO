#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pmnfo {

struct FileReadResult {
    std::vector<std::uint8_t> bytes;
    bool ok = false;
    const char* error = nullptr;
};

constexpr std::size_t max_file_size = 16ULL * 1024ULL * 1024ULL;

FileReadResult read_file(const std::wstring& path, std::size_t max_bytes = max_file_size);
bool file_exists(const std::wstring& path);
bool create_directory(const std::wstring& path);
bool write_text_file(const std::wstring& path, std::string_view text);
// Writes `path + ".tmp"` and then replaces `path` with it in one step, so an interrupted save
// leaves the previous file intact; on failure the temporary file is removed.
bool write_text_file_atomic(const std::wstring& path, std::string_view text);
std::optional<std::string> read_text_file(const std::wstring& path);
std::wstring settings_directory();

} // namespace pmnfo
