#include "pmnfo/box_glyphs.h"
#include "test_support.h"

#include <map>
#include <set>
#include <string>
#include <vector>

using pmnfo::builtin_glyph_shape;
using pmnfo::PixelCell;

namespace {

constexpr PixelCell cell{0, 0, 9, 16};

// The shape of `cp` in `cell` as rows of '#' (filled) and '_' (empty).
std::vector<std::string> raster(char32_t cp, const PixelCell& c = cell) {
    std::vector<std::string> rows(static_cast<std::size_t>(c.y1 - c.y0),
                                  std::string(static_cast<std::size_t>(c.x1 - c.x0), '_'));
    const pmnfo::BuiltinGlyphShape shape = builtin_glyph_shape(cp, c);
    for (const pmnfo::PixelRect& r : shape.rects) {
        for (int y = r.y0; y < r.y1; ++y) {
            for (int x = r.x0; x < r.x1; ++x) {
                rows[static_cast<std::size_t>(y - c.y0)][static_cast<std::size_t>(x - c.x0)] = '#';
            }
        }
    }
    return rows;
}

// Covered rows of the left/right edge column, or covered columns of the top/bottom edge row.
std::set<int> edge(const std::vector<std::string>& g, char side) {
    std::set<int> out;
    if (side == 'l' || side == 'r') {
        const std::size_t x = side == 'l' ? 0 : g[0].size() - 1;
        for (std::size_t y = 0; y < g.size(); ++y) {
            if (g[y][x] == '#') {
                out.insert(static_cast<int>(y));
            }
        }
    } else {
        const std::string& row = side == 't' ? g.front() : g.back();
        for (std::size_t x = 0; x < row.size(); ++x) {
            if (row[x] == '#') {
                out.insert(static_cast<int>(x));
            }
        }
    }
    return out;
}

// Every arm reaches the cell edge with the same profile as the straight line of its weight, so
// any two neighbouring box characters join exactly.
void test_edges_join() {
    const std::map<char, std::set<int>> horizontal = {{'l', edge(raster(U'─'), 'r')},
                                                      {'h', edge(raster(U'━'), 'r')},
                                                      {'d', edge(raster(U'═'), 'r')}};
    const std::map<char, std::set<int>> vertical = {{'l', edge(raster(U'│'), 'b')},
                                                    {'h', edge(raster(U'┃'), 'b')},
                                                    {'d', edge(raster(U'║'), 'b')}};
    TEST_ASSERT(horizontal.at('l') == (std::set<int>{7}));
    TEST_ASSERT(horizontal.at('d') == (std::set<int>{6, 8}));
    TEST_ASSERT(vertical.at('d') == (std::set<int>{3, 5}));
    // up, right, down, left as in the table: check a representative set of every kind
    const std::vector<std::pair<char32_t, std::string>> glyphs = {
        {U'┌', "-ll-"}, {U'┼', "llll"}, {U'╋', "hhhh"}, {U'╔', "-dd-"}, {U'╗', "--dd"},
        {U'╚', "dd--"}, {U'╝', "d--d"}, {U'╠', "ddd-"}, {U'╣', "d-dd"}, {U'╦', "-ddd"},
        {U'╩', "dd-d"}, {U'╬', "dddd"}, {U'╒', "-dl-"}, {U'╓', "-ld-"}, {U'╞', "ldl-"},
        {U'╟', "dld-"}, {U'╤', "-dld"}, {U'╪', "ldld"}, {U'╫', "dldl"}, {U'┝', "lhl-"}};
    for (const auto& [cp, arms] : glyphs) {
        const std::vector<std::string> g = raster(cp);
        const char sides[4] = {'t', 'r', 'b', 'l'};
        for (std::size_t i = 0; i < 4; ++i) {
            const std::set<int> got = edge(g, sides[i]);
            const bool horiz = (i == 1 || i == 3);
            const std::set<int> want = arms[i] == '-' ? std::set<int>{}
                                       : horiz        ? horizontal.at(arms[i])
                                                      : vertical.at(arms[i]);
            TEST_ASSERT(got == want);
        }
    }
}

void test_double_corner_and_cross() {
    const std::vector<std::string> corner = raster(U'╔'); // ╔
    TEST_ASSERT(corner[5] == "_________");
    TEST_ASSERT(corner[6] == "___######");
    TEST_ASSERT(corner[7] == "___#_____");
    TEST_ASSERT(corner[8] == "___#_####");
    TEST_ASSERT(corner[15] == "___#_#___");
    const std::vector<std::string> cross = raster(U'┼'); // ┼
    TEST_ASSERT(cross[7] == "#########");
    TEST_ASSERT(cross[0] == "____#____");
    TEST_ASSERT(cross[15] == "____#____");
    const std::vector<std::string> through = raster(U'╪'); // ╪: the single line crosses
    TEST_ASSERT(through[6] == "#########" && through[7] == "____#____" &&
                through[8] == "#########");
    const std::vector<std::string> stop = raster(U'╟'); // ╟: the single arm stops
    TEST_ASSERT(stop[7] == "___#_####");
    const std::vector<std::string> tee = raster(U'╠'); // ╠: left line straight through
    TEST_ASSERT(tee[0] == "___#_#___");
    TEST_ASSERT(tee[6] == "___#_####");
    TEST_ASSERT(tee[7] == "___#_____");
    TEST_ASSERT(tee[8] == "___#_####");
}

void test_blocks_and_shades() {
    const std::vector<std::string> full = raster(U'█');
    for (const std::string& row : full) {
        TEST_ASSERT(row == "#########");
    }
    const std::vector<std::string> upper = raster(U'▀'); // ▀
    TEST_ASSERT(upper[7] == "#########" && upper[8] == "_________");
    const std::vector<std::string> left = raster(U'▌'); // ▌ (9 px: 5 + 4)
    TEST_ASSERT(left[0] == "#####____");
    const std::vector<std::string> right = raster(U'▐'); // ▐ completes ▌ exactly
    TEST_ASSERT(right[0] == "_____####");
    const std::vector<std::string> quad = raster(U'▚'); // ▚
    TEST_ASSERT(quad[0] == "#####____");
    TEST_ASSERT(quad[15] == "_____####");
    const std::vector<std::string> square = raster(U'■'); // ■ 6 px (5/8 of 9, rounded)
    TEST_ASSERT(square[7] == "_######__");
    TEST_ASSERT(builtin_glyph_shape(U'░', cell).shade == 0.25f);
    TEST_ASSERT(builtin_glyph_shape(U'▒', cell).shade == 0.5f);
    TEST_ASSERT(builtin_glyph_shape(U'▓', cell).shade == 0.75f);
    TEST_ASSERT(builtin_glyph_shape(U'╱', cell).diagonals == 1);
    TEST_ASSERT(builtin_glyph_shape(U'╳', cell).diagonals == 3);
    TEST_ASSERT(!pmnfo::has_builtin_glyph(U'A') && !pmnfo::has_builtin_glyph(U'□'));
    TEST_ASSERT(builtin_glyph_shape(U'A', cell).rects.empty());
    TEST_ASSERT(builtin_glyph_shape(U'█', PixelCell{0, 0, 0, 16}).rects.empty());
    // Zoomed cell: 2 px light lines, still joining at the edges.
    const PixelCell big{0, 0, 18, 32};
    const std::vector<std::string> wide = raster(U'─', big);
    TEST_ASSERT(wide[15] == std::string(18, '#') && wide[16] == std::string(18, '#'));
}

} // namespace

void run_box_glyphs_tests() {
    test_edges_join();
    test_double_corner_and_cross();
    test_blocks_and_shades();
}
