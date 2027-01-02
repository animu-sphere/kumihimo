#pragma once

// Line breaks of Unicode Standard Annex #14, over the tables that
// scripts/generate-unicode-tables.py writes.

#include "../text/generated/line_properties.hpp"
#include <cstdint>

namespace kumihimo::detail {

// Bits 0 to 5 of a property byte: Line_Break as LB1 resolves it. `qi` and `qf` are the QU scalars of
// General_Category Pi and Pf, initial and final quotation marks.
enum class LineBreak : std::uint8_t {
    al,
    bk,
    cr,
    lf,
    nl,
    sp,
    zw,
    wj,
    gl,
    cm,
    zwj,
    op,
    cl,
    cp,
    ex,
    sy,
    is,
    qu,
    qi,
    qf,
    ns,
    b2,
    cb,
    ba,
    hh,
    hy,
    bb,
    hl,
    in,
    nu,
    pr,
    po,
    id,
    eb,
    em,
    jl,
    jv,
    jt,
    h2,
    h3,
    ap,
    ak,
    as,
    vf,
    vi,
    ri
};

struct LineProperties {
    LineBreak line = LineBreak::al;
    bool east_asian = false;              // Bit 6: East_Asian_Width F, W or H.
    bool unassigned_pictographic = false; // Bit 7: Extended_Pictographic without an assigned character.
};

inline LineProperties line_properties_of(char32_t scalar) {
    if (scalar >= 0x110000) return {};
    const std::size_t block = line_blocks[scalar / line_block_size];
    const auto bits = line_properties[block * line_block_size + scalar % line_block_size];
    return {static_cast<LineBreak>(bits & 0x3f), (bits & 0x40) != 0, (bits & 0x80) != 0};
}

} // namespace kumihimo::detail
