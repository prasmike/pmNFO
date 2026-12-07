#include "pmnfo/box_glyphs.h"

#include <algorithm>
#include <array>
#include <cstddef>

namespace pmnfo {

namespace {

enum class Stroke : std::uint8_t { none, light, heavy, dbl };

// Arms of U+2500-U+257F, one string per code point in the order up, right, down, left:
// '-' none, 'l' light, 'h' heavy, 'd' double. Dashed lines are drawn solid, arcs as corners;
// "x" marks the diagonals (U+2571-U+2573).
constexpr std::array<const char*, 128> box_arms = {
    "-l-l", "-h-h", "l-l-", "h-h-", "-l-l", "-h-h", "l-l-", "h-h-", // 2500
    "-l-l", "-h-h", "l-l-", "h-h-", "-ll-", "-hl-", "-lh-", "-hh-", // 2508
    "--ll", "--lh", "--hl", "--hh", "ll--", "lh--", "hl--", "hh--", // 2510
    "l--l", "l--h", "h--l", "h--h", "lll-", "lhl-", "hll-", "llh-", // 2518
    "hlh-", "hhl-", "lhh-", "hhh-", "l-ll", "l-lh", "h-ll", "l-hl", // 2520
    "h-hl", "h-lh", "l-hh", "h-hh", "-lll", "-llh", "-hll", "-hlh", // 2528
    "-lhl", "-lhh", "-hhl", "-hhh", "ll-l", "ll-h", "lh-l", "lh-h", // 2530
    "hl-l", "hl-h", "hh-l", "hh-h", "llll", "lllh", "lhll", "lhlh", // 2538
    "hlll", "llhl", "hlhl", "hllh", "hhll", "llhh", "lhhl", "hhlh", // 2540
    "lhhh", "hlhh", "hhhl", "hhhh", "-l-l", "-h-h", "l-l-", "h-h-", // 2548
    "-d-d", "d-d-", "-dl-", "-ld-", "-dd-", "--ld", "--dl", "--dd", // 2550
    "ld--", "dl--", "dd--", "l--d", "d--l", "d--d", "ldl-", "dld-", // 2558
    "ddd-", "l-ld", "d-dl", "d-dd", "-dld", "-ldl", "-ddd", "ld-d", // 2560
    "dl-l", "dd-d", "ldld", "dldl", "dddd", "-ll-", "--ll", "l--l", // 2568
    "ll--", "x",    "x",    "x",    "---l", "l---", "-l--", "--l-", // 2570
    "---h", "h---", "-h--", "--h-", "-h-l", "l-h-", "-l-h", "h-l-", // 2578
};

Stroke stroke_of(char c) noexcept {
    switch (c) {
    case 'l':
        return Stroke::light;
    case 'h':
        return Stroke::heavy;
    case 'd':
        return Stroke::dbl;
    default:
        return Stroke::none;
    }
}

// Pixel band of a stroke centred in [lo, hi): a light or heavy line, or the outer edges of a
// double line (two light lines with a light-width gap, 3 light widths in total).
struct Band {
    int start = 0;
    int end = 0;
};

Band band(Stroke s, int lo, int hi, int light) noexcept {
    const int t = (s == Stroke::heavy) ? 2 * light : (s == Stroke::dbl ? 3 * light : light);
    const int start = lo + (hi - lo - t) / 2;
    return {start, start + t};
}

struct Arms {
    std::array<Stroke, 4> s{}; // up, right, down, left
    Stroke up() const noexcept {
        return s[0];
    }
    Stroke right() const noexcept {
        return s[1];
    }
    Stroke down() const noexcept {
        return s[2];
    }
    Stroke left() const noexcept {
        return s[3];
    }
};

// One axis of the cell, so the horizontal and vertical arms share the same code: `lo`/`hi`
// along the arm, `cross_lo`/`cross_hi` across it.
struct Axis {
    int lo;
    int hi;
    int cross_lo;
    int cross_hi;
};

// Where a non-double arm starts (towards `hi`) or ends (towards `lo`) at the centre, given the
// strokes across it (`before`/`after` = the two perpendicular arms) and the opposite arm.
int single_arm_join(Stroke before,
                    Stroke after,
                    Stroke opposite,
                    bool towards_hi,
                    const Axis& a,
                    int light) noexcept {
    const Band d = band(Stroke::dbl, a.lo, a.hi, light);
    const bool dbl_before = before == Stroke::dbl;
    const bool dbl_after = after == Stroke::dbl;
    // A single line that continues on the other side (╪ ╫) crosses the double lines; one that
    // ends at them (╟ ╤) stops at the double line.
    if ((dbl_before || dbl_after) && opposite == Stroke::none) {
        // A corner (double on one side only, nothing opposite) reaches the far double line;
        // a through line or a tee stops at the near one.
        const bool corner = dbl_before != dbl_after;
        if (towards_hi) {
            return corner ? d.start : d.start + 2 * light;
        }
        return corner ? d.end : d.start + light;
    }
    int start = band(Stroke::light, a.lo, a.hi, light).start;
    int end = band(Stroke::light, a.lo, a.hi, light).end;
    for (const Stroke p : {before, after}) {
        if (p != Stroke::none) {
            start = std::min(start, band(p, a.lo, a.hi, light).start);
            end = std::max(end, band(p, a.lo, a.hi, light).end);
        }
    }
    return towards_hi ? start : end;
}

// Where one line of a double arm starts/ends at the centre: `side` is the perpendicular arm on
// that line's side, `other` the one on the other side.
int double_line_join(Stroke side, Stroke other, bool towards_hi, const Axis& a, int light) {
    const Band d = band(Stroke::dbl, a.lo, a.hi, light);
    if (side == Stroke::dbl) {
        return towards_hi ? d.start + 2 * light : d.start + light; // leave the crossing gap
    }
    if (side != Stroke::none) {
        const Band b = band(side, a.lo, a.hi, light);
        return towards_hi ? b.start : b.end; // touch the single stroke
    }
    if (other != Stroke::none && other != Stroke::dbl) {
        const Band b = band(other, a.lo, a.hi, light);
        return towards_hi ? b.start : b.end; // a corner onto a single stroke
    }
    return towards_hi ? d.start : d.end; // outer corner, or a through line
}

void add(std::vector<PixelRect>& out, int x0, int y0, int x1, int y1) {
    if (x1 > x0 && y1 > y0) {
        out.push_back({x0, y0, x1, y1});
    }
}

// Horizontal arms (right and left) of `arms` in `cell`.
void horizontal_arms(const Arms& arms, const PixelCell& c, int light, std::vector<PixelRect>& r) {
    const Axis ax{c.x0, c.x1, c.y0, c.y1};
    for (const bool right : {true, false}) {
        const Stroke s = right ? arms.right() : arms.left();
        if (s == Stroke::none) {
            continue;
        }
        if (s != Stroke::dbl) {
            const Band b = band(s, c.y0, c.y1, light);
            const int join = single_arm_join(
                arms.up(), arms.down(), right ? arms.left() : arms.right(), right, ax, light);
            right ? add(r, join, b.start, c.x1, b.end) : add(r, c.x0, b.start, join, b.end);
            continue;
        }
        const Band d = band(Stroke::dbl, c.y0, c.y1, light);
        for (const bool top : {true, false}) {
            const int y = top ? d.start : d.start + 2 * light;
            const int join = double_line_join(
                top ? arms.up() : arms.down(), top ? arms.down() : arms.up(), right, ax, light);
            right ? add(r, join, y, c.x1, y + light) : add(r, c.x0, y, join, y + light);
        }
    }
}

// Vertical arms (down and up) of `arms` in `cell`.
void vertical_arms(const Arms& arms, const PixelCell& c, int light, std::vector<PixelRect>& r) {
    const Axis ay{c.y0, c.y1, c.x0, c.x1};
    for (const bool down : {true, false}) {
        const Stroke s = down ? arms.down() : arms.up();
        if (s == Stroke::none) {
            continue;
        }
        if (s != Stroke::dbl) {
            const Band b = band(s, c.x0, c.x1, light);
            const int join = single_arm_join(
                arms.left(), arms.right(), down ? arms.up() : arms.down(), down, ay, light);
            down ? add(r, b.start, join, b.end, c.y1) : add(r, b.start, c.y0, b.end, join);
            continue;
        }
        const Band d = band(Stroke::dbl, c.x0, c.x1, light);
        for (const bool left_line : {true, false}) {
            const int x = left_line ? d.start : d.start + 2 * light;
            const int join = double_line_join(left_line ? arms.left() : arms.right(),
                                              left_line ? arms.right() : arms.left(),
                                              down,
                                              ay,
                                              light);
            down ? add(r, x, join, x + light, c.y1) : add(r, x, c.y0, x + light, join);
        }
    }
}

// Rectangle in eighths of the cell: [x0, x1) x [y0, y1) out of 8.
struct Eighths {
    std::uint8_t x0, y0, x1, y1;
};

PixelRect from_eighths(const Eighths& e, const PixelCell& c) noexcept {
    const int w = c.x1 - c.x0;
    const int h = c.y1 - c.y0;
    return {c.x0 + (w * e.x0 + 4) / 8,
            c.y0 + (h * e.y0 + 4) / 8,
            c.x0 + (w * e.x1 + 4) / 8,
            c.y0 + (h * e.y1 + 4) / 8};
}

// Blocks U+2580-U+259F (shades U+2591-U+2593 are handled separately).
std::vector<Eighths> block_parts(char32_t cp) {
    constexpr Eighths ul{0, 0, 4, 4};
    constexpr Eighths ur{4, 0, 8, 4};
    constexpr Eighths ll{0, 4, 4, 8};
    constexpr Eighths lr{4, 4, 8, 8};
    if (cp >= U'▁' && cp <= U'█') { // lower 1/8 .. full block
        return {{0, static_cast<std::uint8_t>(8 - (cp - U'▀')), 8, 8}};
    }
    if (cp >= U'▉' && cp <= U'▏') { // left 7/8 .. 1/8
        return {{0, 0, static_cast<std::uint8_t>(8 - (cp - U'█')), 8}};
    }
    switch (cp) {
    case U'▀':
        return {{0, 0, 8, 4}};
    case U'▐':
        return {{4, 0, 8, 8}};
    case U'▔':
        return {{0, 0, 8, 1}};
    case U'▕':
        return {{7, 0, 8, 8}};
    case U'▖':
        return {ll};
    case U'▗':
        return {lr};
    case U'▘':
        return {ul};
    case U'▙':
        return {ul, ll, lr};
    case U'▚':
        return {ul, lr};
    case U'▛':
        return {ul, ur, ll};
    case U'▜':
        return {ul, ur, lr};
    case U'▝':
        return {ur};
    case U'▞':
        return {ur, ll};
    case U'▟':
        return {ur, ll, lr};
    default:
        return {};
    }
}

int light_width(const PixelCell& c) noexcept {
    return std::max(1, ((c.y1 - c.y0) + 8) / 16);
}

} // namespace

bool has_builtin_glyph(char32_t cp) noexcept {
    return (cp >= U'─' && cp <= U'▟') || cp == U'■';
}

BuiltinGlyphShape builtin_glyph_shape(char32_t cp, const PixelCell& cell) {
    BuiltinGlyphShape out;
    if (!has_builtin_glyph(cp) || cell.x1 <= cell.x0 || cell.y1 <= cell.y0) {
        return out;
    }
    const int light = light_width(cell);
    out.line_px = light;
    if (cp <= U'╿') {
        const char* arms_text = box_arms[static_cast<std::size_t>(cp - U'─')];
        if (arms_text[0] == 'x') {
            out.diagonals = (cp == U'╱') ? 1 : (cp == U'╲' ? 2 : 3);
            return out;
        }
        Arms arms;
        for (std::size_t i = 0; i < 4; ++i) {
            arms.s[i] = stroke_of(arms_text[i]);
        }
        horizontal_arms(arms, cell, light, out.rects);
        vertical_arms(arms, cell, light, out.rects);
        return out;
    }
    if (cp >= U'░' && cp <= U'▓') {
        out.shade = 0.25f * static_cast<float>(cp - U'▐');
        return out;
    }
    if (cp == U'■') { // a square of 5/8 of the cell width, centred
        const int w = cell.x1 - cell.x0;
        const int side = std::max(1, (w * 5 + 4) / 8);
        const int x0 = cell.x0 + (w - side) / 2;
        const int y0 = cell.y0 + ((cell.y1 - cell.y0) - side) / 2;
        add(out.rects, x0, y0, x0 + side, y0 + side);
        return out;
    }
    for (const Eighths& e : block_parts(cp)) {
        const PixelRect r = from_eighths(e, cell);
        add(out.rects, r.x0, r.y0, r.x1, r.y1);
    }
    return out;
}

} // namespace pmnfo
