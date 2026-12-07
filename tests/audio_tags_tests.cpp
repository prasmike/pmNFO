#include "pmnfo/audio_tags.h"
#include "test_support.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace {

using Bytes = std::vector<std::uint8_t>;

void put(Bytes& b, const std::string& s) {
    b.insert(b.end(), s.begin(), s.end());
}

void put_be32(Bytes& b, std::uint32_t v) {
    for (int s = 24; s >= 0; s -= 8) {
        b.push_back(static_cast<std::uint8_t>(v >> s));
    }
}

void put_le32(Bytes& b, std::uint32_t v) {
    for (int s = 0; s <= 24; s += 8) {
        b.push_back(static_cast<std::uint8_t>(v >> s));
    }
}

void put_syncsafe(Bytes& b, std::uint32_t v) {
    for (int s = 21; s >= 0; s -= 7) {
        b.push_back(static_cast<std::uint8_t>((v >> s) & 0x7F));
    }
}

// A v2.3/v2.4 frame: id, size (syncsafe for v2.4 unless `plain`), no flags, then data.
void put_frame(
    Bytes& b, const std::string& id, const Bytes& data, int version, bool plain = false) {
    put(b, id);
    if (version == 4 && !plain) {
        put_syncsafe(b, static_cast<std::uint32_t>(data.size()));
    } else {
        put_be32(b, static_cast<std::uint32_t>(data.size()));
    }
    b.push_back(0);
    b.push_back(0);
    b.insert(b.end(), data.begin(), data.end());
}

Bytes text(std::uint8_t encoding, const std::string& bytes) {
    Bytes d{encoding};
    put(d, bytes);
    return d;
}

Bytes id3_tag(int version, const Bytes& body, std::uint8_t flags = 0) {
    Bytes t;
    put(t, "ID3");
    t.push_back(static_cast<std::uint8_t>(version));
    t.push_back(0);
    t.push_back(flags);
    put_syncsafe(t, static_cast<std::uint32_t>(body.size()));
    t.insert(t.end(), body.begin(), body.end());
    return t;
}

// MPEG-1 Layer III frame header: 320 kbps, 44.1 kHz, stereo; followed by `size` zero bytes.
Bytes mp3_frames(std::size_t size) {
    Bytes f{0xFF, 0xFB, 0xE0, 0x00};
    f.resize(size, 0);
    return f;
}

pmnfo::AudioTags tags_of(const Bytes& b, const wchar_t* ext = L"MP3") {
    const pmnfo::MemorySource src(b);
    return pmnfo::read_audio_tags(src, ext);
}

void test_text_decoders() {
    const Bytes utf16le{0xFF, 0xFE, 'A', 0, 0x51, 0x01, 0, 0, 'x', 0}; // "Aő" + terminator
    TEST_ASSERT(pmnfo::decode_id3_text(1, utf16le.data(), utf16le.size()) == L"Aő");
    const Bytes utf16be{0x00, 'B', 0x01, 0x71};
    TEST_ASSERT(pmnfo::decode_id3_text(2, utf16be.data(), utf16be.size()) == L"Bű");
    const Bytes utf8{0xC3, 0x81, 'r', 'v', 0xC3, 0xAD, 'z'};
    TEST_ASSERT(pmnfo::decode_id3_text(3, utf8.data(), utf8.size()) == L"Árvíz");
    const Bytes latin{'T', 0xE9, 'l', ' ', ' ', 0, 'z'};
    TEST_ASSERT(pmnfo::decode_id3_text(0, latin.data(), latin.size()) == L"Tél");
    // Undeclared encodings: valid UTF-8 is read as UTF-8, anything else as ISO-8859-1.
    const Bytes legacy_utf8{'W', 'a', 'v', ' ', 'C', 0xC3, 0xAD, 'm'};
    TEST_ASSERT(pmnfo::decode_legacy_text(legacy_utf8.data(), legacy_utf8.size()) ==
                L"Wav C\u00EDm");
    const Bytes legacy_latin{'C', 0xED, 'm'};
    TEST_ASSERT(pmnfo::decode_legacy_text(legacy_latin.data(), legacy_latin.size()) == L"C\u00EDm");
    // A PSID author field: 32 bytes, ISO-8859-1, NUL-padded (decoded up to the first NUL).
    const Bytes psid_author = {
        'C', 'h', 'r', 'i', 's', ' ', 'H', 0xFC, 'l', 's', 'b', 'e', 'c', 'k'};
    TEST_ASSERT(pmnfo::decode_legacy_text(psid_author.data(), psid_author.size()) ==
                L"Chris H\u00FClsbeck");
    const Bytes bad_utf8{'a', 0xC3, 'b'};
    TEST_ASSERT(pmnfo::decode_utf8_text(bad_utf8.data(), bad_utf8.size()) == L"a�b");
}

void test_id3v23_and_cbr() {
    Bytes body;
    put_frame(body, "TIT2", Bytes{1, 0xFF, 0xFE, 0x50, 0x01, 'k', 0}, 3); // "Ők"
    put_frame(body, "TPE1", text(0, "Purple Motion"), 3);
    put_frame(body, "TALB", text(0, "Second Reality"), 3);
    body.resize(body.size() + 64, 0); // padding
    Bytes file = id3_tag(3, body);
    const Bytes audio = mp3_frames(4000);
    file.insert(file.end(), audio.begin(), audio.end());
    const pmnfo::AudioTags t = tags_of(file);
    TEST_ASSERT(t.title == L"Ők");
    TEST_ASSERT(t.artist == L"Purple Motion");
    TEST_ASSERT(t.album == L"Second Reality");
    TEST_ASSERT(pmnfo::format_line(t.stream) == L"MP3 · 320 kbps · 44.1 kHz · Stereo");
    TEST_ASSERT_EQ(t.stream.duration_ms, 100U); // CBR: 4000 bytes at 320 kbit/s
}

void test_id3v24_sizes() {
    const std::string long_title(200, 't'); // > 127 bytes: syncsafe and plain sizes differ
    for (const bool plain : {false, true}) {
        Bytes body;
        put_frame(body, "TIT2", text(3, long_title), 4, plain);
        put_frame(body, "TPE1", text(3, "\xC3\x9Cnnep"), 4, plain);
        const pmnfo::AudioTags t = tags_of(id3_tag(4, body));
        TEST_ASSERT(t.title == std::wstring(200, L't'));
        TEST_ASSERT(t.artist == L"Ünnep");
    }
}

void test_id3v22_unsync_and_extended() {
    Bytes v22;
    put(v22, "TT2");
    const Bytes d = text(0, "Old Tag");
    v22.push_back(0);
    v22.push_back(0);
    v22.push_back(static_cast<std::uint8_t>(d.size()));
    v22.insert(v22.end(), d.begin(), d.end());
    TEST_ASSERT(tags_of(id3_tag(2, v22)).title == L"Old Tag");
    // v2.3 with an extended header and whole-tag unsynchronisation (0xFF 0x00 in the text).
    Bytes body{0, 0, 0, 6, 0, 0, 0, 0, 0, 0};
    Bytes frame;
    put_frame(frame, "TIT2", Bytes{0, 'a', 0xFF, 'b'}, 3);
    body.insert(body.end(), frame.begin(), frame.end());
    Bytes unsynced;
    for (const std::uint8_t c : body) {
        unsynced.push_back(c);
        if (c == 0xFF) {
            unsynced.push_back(0x00);
        }
    }
    TEST_ASSERT(tags_of(id3_tag(3, unsynced, 0x80 | 0x40)).title == L"aÿb");
}

Bytes id3v1(const std::string& title, const std::string& artist) {
    Bytes v1;
    put(v1, "TAG");
    std::string t = title.substr(0, 30);
    t.resize(30, '\0');
    std::string a = artist.substr(0, 30);
    a.resize(30, '\0');
    put(v1, t);
    put(v1, a);
    v1.resize(128, 0);
    return v1;
}

Bytes lyrics3(const std::vector<std::pair<std::string, std::string>>& fields) {
    Bytes block;
    put(block, "LYRICSBEGIN");
    for (const auto& [id, value] : fields) {
        put(block, id);
        std::string len = std::to_string(value.size());
        put(block, std::string(5 - len.size(), '0') + len);
        put(block, value);
    }
    std::string size = std::to_string(block.size());
    put(block, std::string(6 - size.size(), '0') + size);
    put(block, "LYRICS200");
    return block;
}

void test_id3v1_and_lyrics3() {
    const std::string full_title = "A Very Long Song Title That ID3v1 Cuts After Thirty";
    const std::string full_artist = "An Artist Name Longer Than Thirty Characters";
    Bytes file = mp3_frames(2000);
    const Bytes l3 =
        lyrics3({{"IND", "10"}, {"ETT", full_title}, {"EAR", full_artist}, {"LYR", "la la"}});
    const Bytes v1 = id3v1(full_title, full_artist);
    file.insert(file.end(), l3.begin(), l3.end());
    file.insert(file.end(), v1.begin(), v1.end());
    pmnfo::AudioTags t = tags_of(file);
    TEST_ASSERT(t.title == std::wstring(full_title.begin(), full_title.end()));
    TEST_ASSERT(t.artist == std::wstring(full_artist.begin(), full_artist.end()));
    // ID3v1 alone gives the cut values.
    Bytes only_v1 = mp3_frames(2000);
    only_v1.insert(only_v1.end(), v1.begin(), v1.end());
    TEST_ASSERT(tags_of(only_v1).title.size() == 30U);
    // Lyrics3v2 without ID3v1 at the very end.
    Bytes no_v1 = mp3_frames(2000);
    no_v1.insert(no_v1.end(), l3.begin(), l3.end());
    TEST_ASSERT(tags_of(no_v1).artist == std::wstring(full_artist.begin(), full_artist.end()));
    // An inconsistent Lyrics3v2 block is ignored: the ID3v1 values remain.
    Bytes broken = mp3_frames(2000);
    Bytes bad = l3;
    bad[11 + 3] = 'X'; // non-digit in the first field length
    broken.insert(broken.end(), bad.begin(), bad.end());
    broken.insert(broken.end(), v1.begin(), v1.end());
    TEST_ASSERT(tags_of(broken).title.size() == 30U);
}

void test_broken_and_vbr() {
    Bytes oversized{'I', 'D', '3', 3, 0, 0, 0x7F, 0x7F, 0x7F, 0x7F};
    put_frame(oversized, "TIT2", text(0, "Partial"), 3);
    TEST_ASSERT(tags_of(oversized).title == L"Partial"); // truncated tag, no crash
    TEST_ASSERT(tags_of(Bytes{'I', 'D', '3'}).title.empty());
    // Xing VBR: 1000 frames in 100000 bytes.
    Bytes vbr = mp3_frames(100000);
    const std::string xing = "Xing";
    std::copy(xing.begin(), xing.end(), vbr.begin() + 36);
    vbr[36 + 7] = 0x01; // flags: frame count present
    vbr[36 + 10] = 0x03;
    vbr[36 + 11] = 0xE8; // 1000
    const pmnfo::AudioTags t = tags_of(vbr);
    const int expected =
        static_cast<int>(100000.0 * 8.0 / (1000.0 * 1152.0 / 44100.0) / 1000.0 + 0.5);
    TEST_ASSERT(t.stream.vbr);
    TEST_ASSERT_EQ(t.stream.bitrate_kbps, expected);
    TEST_ASSERT(pmnfo::format_line(t.stream).find(L"(VBR)") != std::wstring::npos);
    TEST_ASSERT_EQ(t.stream.duration_ms, 26122U); // 1000 frames x 1152 samples at 44.1 kHz
}

Bytes vorbis_comment_body(const std::vector<std::string>& entries) {
    Bytes c;
    put_le32(c, 4);
    put(c, "pmNF");
    put_le32(c, static_cast<std::uint32_t>(entries.size()));
    for (const std::string& e : entries) {
        put_le32(c, static_cast<std::uint32_t>(e.size()));
        put(c, e);
    }
    return c;
}

// One Ogg page carrying `payload` with the given lacing values and granule position.
Bytes ogg_page(const Bytes& payload,
               const std::vector<std::uint8_t>& lacing,
               std::uint64_t granule = 0) {
    Bytes p;
    put(p, "OggS");
    p.resize(6, 0);
    put_le32(p, static_cast<std::uint32_t>(granule));
    put_le32(p, static_cast<std::uint32_t>(granule >> 32U));
    put_le32(p, 77); // serial
    p.resize(26, 0);
    p.push_back(static_cast<std::uint8_t>(lacing.size()));
    p.insert(p.end(), lacing.begin(), lacing.end());
    p.insert(p.end(), payload.begin(), payload.end());
    return p;
}

void test_ogg_comment_across_pages() {
    Bytes ident{0x01};
    put(ident, "vorbis");
    put_le32(ident, 0);
    ident.push_back(2);
    put_le32(ident, 48000);
    put_le32(ident, 0);
    put_le32(ident, 160000);
    put_le32(ident, 0);
    ident.push_back(0xB8);
    ident.push_back(1);
    Bytes comment{0x03};
    put(comment, "vorbis");
    const Bytes body = vorbis_comment_body(
        {std::string(300, 'x') + "=pad", "title=Memento Mori", "ARTIST=Leviathan", "Album=Demo"});
    comment.insert(comment.end(), body.begin(), body.end());
    comment.push_back(1); // framing bit
    const Bytes first(comment.begin(), comment.begin() + 255);
    const Bytes rest(comment.begin() + 255, comment.end());
    Bytes file = ogg_page(ident, {static_cast<std::uint8_t>(ident.size())});
    const Bytes p2 = ogg_page(first, {255});
    const Bytes p3 = ogg_page(rest, {static_cast<std::uint8_t>(rest.size())});
    file.insert(file.end(), p2.begin(), p2.end());
    file.insert(file.end(), p3.begin(), p3.end());
    TEST_ASSERT_EQ(tags_of(file, L"OGG").stream.duration_ms, 0U); // no audio page yet
    const Bytes audio = ogg_page(Bytes(40, 0), {40}, 96000);      // ends at sample 96000
    const Bytes unfinished = ogg_page(Bytes(255, 0), {255}, ~std::uint64_t{0}); // granule -1
    file.insert(file.end(), audio.begin(), audio.end());
    file.insert(file.end(), unfinished.begin(), unfinished.end());
    const pmnfo::AudioTags t = tags_of(file, L"OGG");
    TEST_ASSERT_EQ(t.stream.duration_ms, 2000U); // 96000 samples at 48 kHz
    TEST_ASSERT(t.title == L"Memento Mori");
    TEST_ASSERT(t.artist == L"Leviathan");
    TEST_ASSERT(t.album == L"Demo");
    TEST_ASSERT(pmnfo::format_line(t.stream) == L"Ogg Vorbis · 160 kbps · 48 kHz · Stereo");
}

// Counts the largest single read, to show that big blocks are skipped.
class CountingSource final : public pmnfo::ByteSource {
  public:
    explicit CountingSource(const Bytes& b) : inner_(b) {}
    std::uint64_t size() const noexcept override {
        return inner_.size();
    }
    bool read(std::uint64_t offset, std::size_t n, Bytes& out) const override {
        largest = std::max(largest, n);
        return inner_.read(offset, n, out);
    }
    mutable std::size_t largest = 0;

  private:
    pmnfo::MemorySource inner_;
};

void put_flac_block(Bytes& f, int type, bool last, const Bytes& data) {
    f.push_back(static_cast<std::uint8_t>((last ? 0x80 : 0) | type));
    f.push_back(static_cast<std::uint8_t>(data.size() >> 16));
    f.push_back(static_cast<std::uint8_t>(data.size() >> 8));
    f.push_back(static_cast<std::uint8_t>(data.size()));
    f.insert(f.end(), data.begin(), data.end());
}

void test_flac_skips_picture() {
    Bytes f;
    put(f, "fLaC");
    Bytes info(34, 0);
    // 96000 Hz (20 bits), 2 channels (3 bits: 1), 24 bits per sample (5 bits: 23).
    info[10] = 0x17; // 96000 = 0x17700: bits 19-12
    info[11] = 0x70; // bits 11-4
    info[12] = 0x03; // bits 3-0 (0), channels - 1 = 1 (<< 1), bits per sample - 1 = 23: top bit
    info[13] = 0x70; // bits per sample - 1: low 4 bits (7); total samples bits 35-32: 0
    info[16] = 0x65; // total samples 288000 = 0x046500
    info[15] = 0x04;
    put_flac_block(f, 0, false, info);
    put_flac_block(f, 6, false, Bytes(3 * 1024 * 1024, 0x55)); // 3 MiB PICTURE
    put_flac_block(f, 4, true, vorbis_comment_body({"TITLE=Second Reality", "ARTIST=Skaven"}));
    const CountingSource src(f);
    const pmnfo::AudioTags t = pmnfo::read_audio_tags(src, L"FLAC");
    TEST_ASSERT(t.title == L"Second Reality");
    TEST_ASSERT(t.artist == L"Skaven");
    TEST_ASSERT(pmnfo::format_line(t.stream) == L"FLAC · 24-bit · 96 kHz · Stereo");
    TEST_ASSERT(src.largest < 64U * 1024U);      // the picture was skipped, not read
    TEST_ASSERT_EQ(t.stream.duration_ms, 3000U); // 288000 samples at 96 kHz
}

Bytes wav(bool with_info, std::uint32_t data_bytes = 4) {
    Bytes w;
    put(w, "RIFF");
    put_le32(w, 0);
    put(w, "WAVE");
    put(w, "fmt ");
    put_le32(w, 16);
    const Bytes fmt{1, 0, 1, 0, 0x22, 0x56, 0, 0, 0x44, 0xAC, 0, 0, 2, 0, 16, 0}; // 22050 Hz mono
    w.insert(w.end(), fmt.begin(), fmt.end());
    if (with_info) {
        Bytes list;
        put(list, "INFO");
        put(list, "INAM");
        put_le32(list, 5);
        put(list, "Song");
        list.push_back(0);
        list.push_back(0); // pad to even
        put(list, "IART");
        put_le32(list, 4);
        put(list, "Band");
        put(w, "LIST");
        put_le32(w, static_cast<std::uint32_t>(list.size()));
        w.insert(w.end(), list.begin(), list.end());
    }
    put(w, "data");
    put_le32(w, data_bytes);
    w.resize(w.size() + data_bytes, 0);
    return w;
}

void test_wav() {
    const pmnfo::AudioTags tagged = tags_of(wav(true), L"WAV");
    TEST_ASSERT(tagged.title == L"Song");
    TEST_ASSERT(tagged.artist == L"Band");
    const pmnfo::AudioTags plain = tags_of(wav(false), L"WAV");
    TEST_ASSERT(plain.title.empty() && plain.artist.empty());
    TEST_ASSERT(pmnfo::format_line(plain.stream) == L"WAV · 16-bit · 22.05 kHz · Mono");
    TEST_ASSERT_EQ(tags_of(wav(false, 44100), L"WAV").stream.duration_ms, 1000U); // 2 B x 22050
    Bytes truncated = wav(false, 44100);
    truncated.resize(truncated.size() - 22050); // the data chunk claims more than the file has
    TEST_ASSERT_EQ(tags_of(truncated, L"WAV").stream.duration_ms, 500U);
}

} // namespace

void run_audio_tags_tests() {
    test_text_decoders();
    test_id3v23_and_cbr();
    test_id3v24_sizes();
    test_id3v22_unsync_and_extended();
    test_id3v1_and_lyrics3();
    test_broken_and_vbr();
    test_ogg_comment_across_pages();
    test_flac_skips_picture();
    test_wav();
}
