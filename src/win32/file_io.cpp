#include "pmnfo/file_io.h"

#include "pmnfo/text_convert.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

#ifdef _WIN32
#include <shlobj.h>
#include <windows.h>
#else
#include <cstdio>
#include <filesystem>
#include <fstream>
#endif

namespace pmnfo {
namespace {

#ifndef _WIN32

std::filesystem::path wpath(const std::wstring& wstr) {
    return std::filesystem::path(wide_to_utf8(wstr));
}

#endif

} // namespace

#ifdef _WIN32

FileReadResult read_file(const std::wstring& path, std::size_t max_bytes) {
    HANDLE file = CreateFileW(path.c_str(),
                              GENERIC_READ,
                              FILE_SHARE_READ,
                              nullptr,
                              OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL,
                              nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return {{}, false, "failed to open file"};
    }
    LARGE_INTEGER size = {};
    if (!GetFileSizeEx(file, &size)) {
        CloseHandle(file);
        return {{}, false, "failed to query file size"};
    }
    if (size.QuadPart < 0 || static_cast<std::uint64_t>(size.QuadPart) > max_bytes) {
        CloseHandle(file);
        return {{}, false, "file too large"};
    }
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size.QuadPart));
    if (!bytes.empty()) {
        DWORD read = 0;
        if (!ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr) ||
            read != bytes.size()) {
            CloseHandle(file);
            return {{}, false, "failed to read file"};
        }
    }
    CloseHandle(file);
    return {std::move(bytes), true, nullptr};
}

bool file_exists(const std::wstring& path) {
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

bool create_directory(const std::wstring& path) {
    return CreateDirectoryW(path.c_str(), nullptr) != 0 || GetLastError() == ERROR_ALREADY_EXISTS;
}

bool write_text_file(const std::wstring& path, std::string_view text) {
    HANDLE file = CreateFileW(
        path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD written = 0;
    const bool ok =
        WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) != 0 &&
        written == text.size();
    CloseHandle(file);
    return ok;
}

struct HandleCloser {
    void operator()(HANDLE h) const noexcept {
        if (h != INVALID_HANDLE_VALUE && h != nullptr) {
            CloseHandle(h);
        }
    }
};
using UniqueHandle = std::unique_ptr<void, HandleCloser>;

bool write_and_flush(const std::wstring& path, std::string_view text) {
    const UniqueHandle file(CreateFileW(
        path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (file.get() == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD written = 0;
    return WriteFile(file.get(), text.data(), static_cast<DWORD>(text.size()), &written, nullptr) !=
               0 &&
           written == text.size() && FlushFileBuffers(file.get()) != 0;
}

bool write_text_file_atomic(const std::wstring& path, std::string_view text) {
    const std::wstring tmp = path + L".tmp";
    if (!write_and_flush(tmp, text) ||
        MoveFileExW(tmp.c_str(),
                    path.c_str(),
                    MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) == FALSE) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    return true;
}

std::optional<std::string> read_text_file(const std::wstring& path) {
    auto result = read_file(path);
    if (!result.ok) {
        return std::nullopt;
    }
    return std::string(result.bytes.begin(), result.bytes.end());
}

std::wstring settings_directory() {
    PWSTR path = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &path))) {
        std::wstring result(path);
        CoTaskMemFree(path);
        if (result.empty() || result.back() != L'\\') {
            result += L'\\';
        }
        result += L"pmNFO";
        return result;
    }
    return L"";
}

#else

FileReadResult read_file(const std::wstring& path, std::size_t max_bytes) {
    std::ifstream file(wpath(path), std::ios::binary | std::ios::ate);
    if (!file) {
        return {{}, false, "failed to open file"};
    }
    const auto end = file.tellg();
    if (end < 0) {
        return {{}, false, "failed to query file size"};
    }
    const auto size = static_cast<std::uint64_t>(end);
    if (size > max_bytes) {
        return {{}, false, "file too large"};
    }
    file.seekg(0, std::ios::beg);
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    if (!file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size))) {
        return {{}, false, "failed to read file"};
    }
    return {std::move(bytes), true, nullptr};
}

bool file_exists(const std::wstring& path) {
    return std::filesystem::exists(wpath(path));
}

bool create_directory(const std::wstring& path) {
    return std::filesystem::create_directories(wpath(path));
}

bool write_text_file(const std::wstring& path, std::string_view text) {
    std::ofstream file(wpath(path), std::ios::binary | std::ios::trunc);
    if (!file) {
        return false;
    }
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    return file.good();
}

bool write_text_file_atomic(const std::wstring& path, std::string_view text) {
    const std::wstring tmp = path + L".tmp";
    std::error_code ec;
    if (!write_text_file(tmp, text)) {
        std::filesystem::remove(wpath(tmp), ec);
        return false;
    }
    std::filesystem::rename(wpath(tmp), wpath(path), ec);
    if (ec) {
        std::filesystem::remove(wpath(tmp), ec);
        return false;
    }
    return true;
}

std::optional<std::string> read_text_file(const std::wstring& path) {
    auto result = read_file(path);
    if (!result.ok) {
        return std::nullopt;
    }
    return std::string(result.bytes.begin(), result.bytes.end());
}

std::wstring settings_directory() {
    const char* home = std::getenv("HOME");
    if (home == nullptr) {
        return L"";
    }
    std::filesystem::path dir = std::filesystem::path(home) / ".config" / "pmNFO";
    return dir.wstring();
}

#endif

} // namespace pmnfo
