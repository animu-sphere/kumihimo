#pragma once

#include <kumihimo/style/resolved_style.hpp>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace kumihimo::detail {

struct GridCell {
    std::size_t column = 0;
    std::size_t row = 0;
    std::size_t column_span = 1;
    std::size_t row_span = 1;
};

struct GridPlacement {
    // Why the first unplaced item failed. capacity: no free area. cell: its explicit column or row (`on_row`) puts
    // it past the columns or rows the Grid may have. overlap: its explicit area covers an earlier explicit area.
    enum class Failure : std::uint8_t { capacity, cell, overlap };
    std::vector<GridCell> cells;       // One per placed item, in item order.
    std::size_t columns = 0;           // Explicit columns plus the implicit columns the items needed.
    std::size_t rows = 0;              // Explicit rows plus the implicit rows the items needed.
    std::optional<std::size_t> failed; // First item that could not be placed; later items are not placed.
    Failure failure = Failure::capacity;
    bool on_row = false;
};

// The smallest size of one repeat of a fill column: a points track's clamped size or a fractional minimum.
inline float fill_width(const GridTrack& track) {
    if (track.kind == GridTrack::Kind::points) return std::clamp(track.value, track.minimum, track.maximum);
    return track.kind == GridTrack::Kind::fraction ? track.minimum : 0.f;
}
// How many repeats of a fill column fit `width` with `gap` between them: at least one, at most max_grid_tracks.
inline std::size_t fill_count(const GridTrack& track, float gap, std::optional<float> width) {
    const float each = fill_width(track);
    if (!width || !(each > 0)) return 1;
    const double fit = std::floor((static_cast<double>(*width) + gap) / (static_cast<double>(each) + gap));
    return static_cast<std::size_t>(std::clamp(fit, 1.0, static_cast<double>(max_grid_tracks)));
}

// The Grid's declared shape and placement rules.
struct GridFlow {
    std::size_t columns = 0;       // Explicit (or fill) columns.
    std::size_t rows = 0;          // Explicit rows.
    bool implicit_columns = false; // Columns may follow the explicit ones, up to max_grid_tracks.
    bool implicit_rows = false;    // Rows may follow the explicit ones, up to max_grid_tracks.
    bool narrow = false;           // A column span longer than the columns covers all of them instead of failing.
    bool dense = false;            // Automatic searches start from the Grid's first row, backfilling holes.
};

// Places items in three passes, each in item order. With implicit columns, the column count first grows to cover
// every explicit column plus its span and the widest span. Items with an explicit column and row take exactly that
// area, which must not overlap another such area. Items with only a row take the earliest free columns in that row
// (sparse: past the items this pass already put there). The rest follow one row-major cursor. Sparse: an item with
// only a column moves the cursor to that column, to the next row when that is left of the cursor, then down to the
// first row where it fits; an automatic item takes the first free area at or after the cursor, which then advances
// past it, so earlier holes are never backfilled. Dense: each search starts from the first row (and an automatic
// one from its first column), so an item takes the earliest free area that fits it. Rows past the explicit ones
// exist only with implicit rows, up to max_grid_tracks rows.
inline GridPlacement place_grid(const GridFlow& flow, std::span<const ResolvedStyle* const> items) {
    GridPlacement result;
    const auto fail = [&](std::size_t i, GridPlacement::Failure failure, bool on_row = false) {
        result.failed = i;
        result.failure = failure;
        result.on_row = on_row;
        return result;
    };
    std::size_t columns = flow.columns;
    if (flow.implicit_columns)
        for (std::size_t i = 0; i < items.size(); ++i) {
            const auto& item = *items[i];
            const std::size_t end = item.grid_column.value_or(0) + std::size_t{item.grid_column_span};
            if (end > max_grid_tracks)
                return fail(i, item.grid_column ? GridPlacement::Failure::cell : GridPlacement::Failure::capacity);
            columns = std::max(columns, end);
        }
    const std::size_t rows = flow.rows;
    const std::size_t limit = flow.implicit_rows ? std::max(rows, max_grid_tracks) : rows;
    std::vector<std::vector<bool>> taken(rows, std::vector<bool>(columns, false));
    std::vector<std::optional<GridCell>> cells(items.size());
    const auto free = [&](std::size_t row, std::size_t column, std::size_t width, std::size_t height) {
        for (std::size_t r = row; r < row + height && r < taken.size(); ++r)
            for (std::size_t c = column; c < column + width; ++c)
                if (taken[r][c]) return false;
        return true;
    };
    const auto span = [&](std::size_t i) {
        const std::size_t width = items[i]->grid_column_span;
        return flow.narrow ? std::min(width, columns) : width;
    };
    const auto take = [&](std::size_t i, std::size_t row, std::size_t column) {
        const std::size_t width = span(i), height = items[i]->grid_row_span;
        while (taken.size() < row + height) taken.emplace_back(columns, false);
        for (std::size_t r = row; r < row + height; ++r)
            for (std::size_t c = column; c < column + width; ++c) taken[r][c] = true;
        cells[i] = GridCell{column, row, width, height};
    };
    const auto fits = [&](std::size_t i) {
        const std::size_t width = span(i), height = items[i]->grid_row_span;
        return width >= 1 && height >= 1 && width <= columns && height <= limit;
    };
    for (std::size_t i = 0; i < items.size(); ++i) {
        const auto& item = *items[i];
        if (!item.grid_column || !item.grid_row) continue;
        if (!fits(i)) return fail(i, GridPlacement::Failure::capacity);
        if (*item.grid_column + item.grid_column_span > columns) return fail(i, GridPlacement::Failure::cell);
        if (*item.grid_row + item.grid_row_span > limit) return fail(i, GridPlacement::Failure::cell, true);
        if (!free(*item.grid_row, *item.grid_column, item.grid_column_span, item.grid_row_span))
            return fail(i, GridPlacement::Failure::overlap);
        take(i, *item.grid_row, *item.grid_column);
    }
    std::vector<std::size_t> row_cursor(limit, 0);
    for (std::size_t i = 0; i < items.size(); ++i) {
        const auto& item = *items[i];
        if (item.grid_column || !item.grid_row) continue;
        if (!fits(i)) return fail(i, GridPlacement::Failure::capacity);
        const std::size_t row = *item.grid_row;
        if (row + item.grid_row_span > limit) return fail(i, GridPlacement::Failure::cell, true);
        std::optional<std::size_t> found;
        for (std::size_t c = flow.dense ? 0 : row_cursor[row]; c + item.grid_column_span <= columns && !found; ++c)
            if (free(row, c, item.grid_column_span, item.grid_row_span)) found = c;
        if (!found) return fail(i, GridPlacement::Failure::capacity);
        take(i, row, *found);
        row_cursor[row] = *found + item.grid_column_span;
    }
    std::size_t cursor_row = 0, cursor_column = 0;
    for (std::size_t i = 0; i < items.size(); ++i) {
        const auto& item = *items[i];
        if (item.grid_row) continue;
        if (!fits(i)) return fail(i, GridPlacement::Failure::capacity);
        if (flow.dense) cursor_row = cursor_column = 0;
        const std::size_t width = span(i), height = item.grid_row_span;
        std::optional<std::pair<std::size_t, std::size_t>> found;
        if (item.grid_column) {
            const std::size_t column = *item.grid_column;
            if (column + width > columns) return fail(i, GridPlacement::Failure::cell);
            std::size_t row = cursor_row + (column < cursor_column ? 1 : 0);
            while (row + height <= limit && !free(row, column, width, height)) ++row;
            if (row + height <= limit) found = {row, column};
        } else {
            for (std::size_t row = cursor_row; row + height <= limit && !found; ++row)
                for (std::size_t c = row == cursor_row ? cursor_column : 0; c + width <= columns && !found; ++c)
                    if (free(row, c, width, height)) found = {row, c};
        }
        if (!found) return fail(i, GridPlacement::Failure::capacity);
        take(i, found->first, found->second);
        cursor_row = found->first;
        cursor_column = found->second + width;
    }
    result.columns = columns;
    result.rows = taken.size();
    for (auto& cell : cells) result.cells.push_back(*cell);
    return result;
}

} // namespace kumihimo::detail
