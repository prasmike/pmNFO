#include "pmnfo/file_io.h"
#include "test_support.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

using pmnfo::create_directory;
using pmnfo::file_exists;
using pmnfo::max_file_size;
using pmnfo::read_file;
using pmnfo::read_text_file;
using pmnfo::write_text_file;
using pmnfo::write_text_file_atomic;

namespace {

fs::path make_temp_dir() {
    return fs::temp_directory_path() / (L"pmnfo_test_" + std::to_wstring(std::rand()));
}

} // namespace

void run_file_io_tests() {
    {
        auto result = read_file(L"/nonexistent/path/that/does/not/exist.nfo");
        TEST_ASSERT(!result.ok);
    }

    {
        fs::path tmp = make_temp_dir();
        create_directory(tmp.wstring());
        fs::path path = tmp / "empty.nfo";
        std::ofstream(path) << "";
        auto result = read_file(path.wstring());
        TEST_ASSERT(result.ok);
        TEST_ASSERT_EQ(result.bytes.size(), 0u);
        fs::remove_all(tmp);
    }

    {
        fs::path tmp = make_temp_dir();
        create_directory(tmp.wstring());
        fs::path path = tmp / "hello.nfo";
        std::ofstream file(path, std::ios::binary);
        file << "Hello\nWorld";
        file.close();
        auto result = read_file(path.wstring());
        TEST_ASSERT(result.ok);
        TEST_ASSERT_EQ(result.bytes.size(), 11u);
        TEST_ASSERT_EQ(result.bytes[0], static_cast<std::uint8_t>('H'));
        fs::remove_all(tmp);
    }

    {
        fs::path tmp = make_temp_dir();
        create_directory(tmp.wstring());
        fs::path path = tmp / L"\u65E5\u672C\u8A9E.nfo";
        std::ofstream file(path, std::ios::binary);
        file << "unicode path";
        file.close();
        TEST_ASSERT(file_exists(path.wstring()));
        auto result = read_file(path.wstring());
        TEST_ASSERT(result.ok);
        TEST_ASSERT_EQ(result.bytes.size(), 12u);
        fs::remove_all(tmp);
    }

    {
        fs::path tmp = make_temp_dir();
        create_directory(tmp.wstring());
        fs::path path = tmp / "huge.nfo";
        std::vector<char> data(max_file_size + 1, 'x');
        std::ofstream file(path, std::ios::binary);
        file.write(data.data(), static_cast<std::streamsize>(data.size()));
        file.close();
        auto result = read_file(path.wstring());
        TEST_ASSERT(!result.ok);
        fs::remove_all(tmp);
    }

    {
        fs::path tmp = make_temp_dir();
        create_directory(tmp.wstring());
        fs::path dir = tmp / "nested";
        TEST_ASSERT(create_directory(dir.wstring()));
        fs::path path = dir / "settings.ini";
        TEST_ASSERT(write_text_file(path.wstring(), "[settings]\nzoom=150\n"));
        auto text = read_text_file(path.wstring());
        TEST_ASSERT(text.has_value());
        TEST_ASSERT_EQ(*text, "[settings]\nzoom=150\n");
        fs::remove_all(tmp);
    }

    { // atomic replace: new content, no temporary file left behind
        fs::path tmp = make_temp_dir();
        create_directory(tmp.wstring());
        fs::path path = tmp / "settings.ini";
        TEST_ASSERT(write_text_file(path.wstring(), "old=1\n"));
        TEST_ASSERT(write_text_file_atomic(path.wstring(), "new=2\n"));
        auto text = read_text_file(path.wstring());
        TEST_ASSERT(text.has_value());
        TEST_ASSERT_EQ(*text, "new=2\n");
        TEST_ASSERT(!fs::exists(tmp / "settings.ini.tmp"));
        // a missing folder fails and leaves nothing behind
        fs::path missing = tmp / "no_such_dir" / "settings.ini";
        TEST_ASSERT(!write_text_file_atomic(missing.wstring(), "x=1\n"));
        TEST_ASSERT(!fs::exists(tmp / "no_such_dir"));
        fs::remove_all(tmp);
    }
}
