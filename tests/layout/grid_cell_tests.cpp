#include <kumihimo/layout/layout_box.hpp>
#include "../check.hpp"
#include <iostream>

using namespace kumihimo;
using kumihimo::test::check;
using kumihimo::test::has;

namespace {
template<class T> T take(Result<T> result) {
    if (!result) {
        std::string message;
        for (const auto& error : result.diagnostics)
            message += error.code + " at " + error.path + ": " + error.message + "\n";
        throw std::runtime_error(message);
    }
    return std::move(*result.value);
}
// A Grid root with `children` empty boxes, three 10-unit columns and no gaps.
struct Fixture {
    std::unique_ptr<UiTree> tree;
    std::vector<ResolvedStyle> styles;
    PlaceholderTextShaper shaper;
    explicit Fixture(std::size_t children) {
        UiDocument document;
        document.root.children.resize(children);
        tree = take(UiTree::create(document));
        styles.resize(tree->size());
        styles[0].display = Display::grid;
        styles[0].grid_columns.assign(3, GridTrack::points(10));
    }
    Result<LayoutResult> compute(Size viewport = {100, 200}) {
        return compute_layout({tree.get(), styles, viewport, &shaper});
    }
    LayoutResult layout(Size viewport = {100, 200}) {
        auto result = take(compute(viewport));
        check(result == take(compute(viewport)), "Grid placement must be deterministic");
        return result;
    }
    void at(std::size_t child, std::uint16_t column, std::optional<std::uint16_t> row) {
        styles[child].grid_column = column;
        styles[child].grid_row = row;
    }
};
Point origin(const LayoutResult& result, std::size_t child) { return result.boxes[child].border_box.origin; }

void explicit_and_automatic_cells() {
    Fixture f(6);
    f.styles[0].grid_rows.assign(3, GridTrack::points(10));
    f.at(1, 1, 1);               // Both indices: exactly column 1, row 1.
    f.styles[4].grid_row = 0;    // Row only: the first free column of row 0.
    f.styles[5].grid_column = 0; // Column only: left of the cursor, so the next row down.
    auto result = f.layout();
    check(origin(result, 1) == Point{10, 10}, "Both indices must place the child exactly");
    check(origin(result, 4) == Point{0, 0}, "A row index must take that row's first free column");
    check(origin(result, 2) == Point{10, 0} && origin(result, 3) == Point{20, 0},
          "Automatic children must skip explicitly placed cells row-major");
    check(origin(result, 5) == Point{0, 10}, "A column left of the cursor must move to the next row");
    check(origin(result, 6) == Point{20, 10}, "The cursor must continue past a column-placed child and taken cells");

    // A column-only child walks down past taken cells in its column; spans cover consecutive tracks.
    Fixture g(3);
    g.styles[0].grid_rows.assign(4, GridTrack::points(10));
    g.at(1, 2, 0);
    g.styles[1].grid_row_span = 2;
    g.styles[2].grid_column = 2;
    g.styles[3].grid_column_span = 2;
    result = g.layout();
    check(origin(result, 2) == Point{20, 20} && result.boxes[1].border_box.size == Size{10, 20},
          "A column-only child must take the first free row in its column");
    check(origin(result, 3) == Point{0, 30}, "Automatic children must follow the cursor and never backfill holes");
}

void implicit_rows() {
    Fixture f(5);
    f.styles[0].grid_columns.assign(2, GridTrack::points(10));
    f.styles[0].grid_rows = {GridTrack::points(10)};
    f.styles[0].grid_auto_rows = GridTrack::points(15);
    f.styles[0].row_gap = 2;
    auto result = f.layout();
    check(origin(result, 3) == Point{0, 12} && origin(result, 5) == Point{0, 29} &&
              result.boxes[5].border_box.size.height == 15,
          "Children past the explicit rows must add rows sized by grid_auto_rows");
    check(result.boxes[0].border_box.size.height == 200, "The root still fills the viewport");

    // Without explicit rows, automatic implicit rows size to their children, and an explicit row adds the rows
    // up to it.
    Fixture g(3);
    g.styles[0].grid_columns.assign(2, GridTrack{});
    g.styles[0].grid_auto_rows = GridTrack{};
    g.styles[1].width = Dimension::points(5);
    g.styles[1].height = Dimension::points(7);
    g.styles[2].width = Dimension::points(6);
    g.styles[2].height = Dimension::points(9);
    g.at(3, 1, 3);
    g.styles[3].height = Dimension::points(4);
    result = g.layout();
    check(origin(result, 1) == Point{0, 0} && origin(result, 2) == Point{5, 0},
          "Automatic children must fill the first implicit row");
    check(origin(result, 3) == Point{5, 9} && result.boxes[3].border_box.size.height == 4,
          "An explicit row past the others must add implicit rows up to it");

    // A fractional implicit row shares a definite Grid height.
    Fixture h(4);
    h.styles[0].grid_columns.assign(2, GridTrack::points(10));
    h.styles[0].grid_auto_rows = GridTrack::fraction();
    result = h.layout({100, 100});
    check(result.boxes[4].border_box == Rect{{10, 50}, {10, 50}}, "Fractional implicit rows must share the height");
}

void rejection() {
    Fixture f(2);
    f.styles[0].grid_rows.assign(2, GridTrack::points(10));
    f.at(1, 0, 0);
    f.at(2, 0, 0);
    auto result = f.compute();
    check(!result && has(result.diagnostics, "grid_overlap", "/styles/2"),
          "Two explicit areas covering one cell must reject at the later child");

    f.at(2, 3, 0);
    result = f.compute();
    check(!result && has(result.diagnostics, "grid_cell", "/styles/2/grid_column"),
          "A column past the explicit columns must reject");
    f.at(2, 1, 2);
    result = f.compute();
    check(!result && has(result.diagnostics, "grid_cell", "/styles/2/grid_row"),
          "A row past the explicit rows must reject without implicit rows");
    f.styles[0].grid_auto_rows = GridTrack{};
    check(bool(f.compute()), "The same row must be accepted with implicit rows");
    f.at(2, 1, 255);
    f.styles[2].grid_row_span = 2;
    result = f.compute();
    check(!result && has(result.diagnostics, "grid_cell", "/styles/2/grid_row"), "Implicit rows must stop at 256 rows");

    Fixture full(4);
    full.styles[0].grid_rows.assign(2, GridTrack::points(10));
    for (std::size_t child = 1; child <= 4; ++child) full.styles[child].grid_row = 0;
    result = full.compute();
    check(!result && has(result.diagnostics, "grid_capacity", "/styles/0"), "A full row must reject a row-only child");

    Fixture many(769);
    many.styles[0].grid_auto_rows = GridTrack{};
    result = many.compute();
    check(!result && has(result.diagnostics, "grid_capacity", "/styles/0"),
          "Automatic children must not need more than 256 rows");

    Fixture bare(1);
    result = bare.compute();
    check(!result && has(result.diagnostics, "grid_tracks", "/styles/0/grid_rows"),
          "A Grid without rows or implicit rows must reject");
    bare.styles[1].grid_column = 256;
    bare.styles[0].grid_auto_rows = GridTrack::fraction(0);
    result = bare.compute();
    check(!result && has(result.diagnostics, "out_of_range", "/styles/1/grid_column") &&
              has(result.diagnostics, "out_of_range", "/styles/0/grid_auto_rows/value") &&
              !has(result.diagnostics, "grid_tracks", "/styles/0/grid_rows"),
          "Out-of-range indices and invalid implicit tracks must reject at their fields");
}
} // namespace

int main() {
    try {
        explicit_and_automatic_cells();
        implicit_rows();
        rejection();
        std::cout << "Grid explicit cells, row-only and column-only placement, implicit rows, overlap, bounds and "
                     "capacity rejection passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
