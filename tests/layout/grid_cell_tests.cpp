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
void implicit_columns() {
    // Explicit cells past the columns add columns of grid_auto_columns, and automatic children flow across them.
    Fixture f(5);
    f.styles[0].grid_rows.assign(2, GridTrack::points(10));
    f.styles[0].grid_auto_columns = GridTrack::points(15);
    f.at(1, 4, 1);
    auto result = f.layout();
    check(result.boxes[1].border_box == Rect{{45, 10}, {15, 10}},
          "A column past the explicit ones must add implicit columns up to it");
    check(result.boxes[5].border_box == Rect{{30, 0}, {15, 10}},
          "Automatic children must flow across implicit columns");

    // A span wider than the explicit columns adds content-sized columns that share its excess.
    Fixture g(2);
    g.styles[0].grid_columns = {GridTrack::points(10)};
    g.styles[0].grid_auto_columns = GridTrack{};
    g.styles[0].grid_auto_rows = GridTrack::points(10);
    g.styles[1].grid_column_span = 3;
    g.styles[1].width = Dimension::points(30);
    result = g.layout();
    check(result.boxes[1].border_box == Rect{{0, 0}, {30, 10}} && result.boxes[2].border_box == Rect{{0, 10}, {10, 10}},
          "A wide span must add implicit columns sized by its contribution");

    // Without explicit columns, the children alone decide the column count.
    Fixture h(2);
    h.styles[0].grid_columns.clear();
    h.styles[0].grid_rows = {GridTrack::points(10)};
    h.styles[0].grid_auto_columns = GridTrack::points(20);
    h.at(1, 1, 0);
    result = h.layout();
    check(origin(result, 1) == Point{20, 0} && result.boxes[2].border_box == Rect{{0, 0}, {20, 10}},
          "Implicit columns alone must cover the children's columns");
}

void dense_flow() {
    // A span that does not fit the rest of a row leaves a hole that only dense placement backfills.
    Fixture f(3);
    f.styles[0].grid_auto_rows = GridTrack::points(10);
    f.styles[2].grid_column_span = 3;
    auto result = f.layout();
    check(origin(result, 2) == Point{0, 10} && origin(result, 3) == Point{0, 20},
          "Sparse placement must never backfill");
    f.styles[0].grid_auto_flow = GridAutoFlow::dense;
    result = f.layout();
    check(origin(result, 2) == Point{0, 10} && origin(result, 3) == Point{10, 0},
          "Dense placement must backfill the earliest hole that fits");

    // A column-only child searches its column from the first row.
    Fixture g(3);
    g.styles[0].grid_auto_rows = GridTrack::points(10);
    g.styles[1].grid_column_span = 2;
    g.styles[2].grid_column_span = 2;
    g.styles[3].grid_column = 2;
    result = g.layout();
    check(origin(result, 3) == Point{20, 10}, "A sparse column-only child must stay at or after the cursor");
    g.styles[0].grid_auto_flow = GridAutoFlow::dense;
    result = g.layout();
    check(origin(result, 3) == Point{20, 0}, "A dense column-only child must take its column's first free row");

    // A row-only child searches its row from the first column.
    Fixture h(3);
    h.styles[0].grid_columns.assign(4, GridTrack::points(10));
    h.styles[0].grid_rows = {GridTrack::points(10)};
    h.at(1, 1, 0);
    h.styles[2].grid_row = 0;
    h.styles[2].grid_column_span = 2;
    h.styles[3].grid_row = 0;
    auto rejected = h.compute();
    check(!rejected && has(rejected.diagnostics, "grid_capacity", "/styles/0"),
          "A sparse row-only child must not return to columns before the row's earlier children");
    h.styles[0].grid_auto_flow = GridAutoFlow::dense;
    result = h.layout();
    check(origin(result, 2) == Point{20, 0} && origin(result, 3) == Point{0, 0},
          "A dense row-only child must take its row's first free column");
}

void implicit_column_rejection() {
    Fixture f(1);
    f.styles[0].grid_rows = {GridTrack::points(10)};
    f.styles[1].grid_column_span = 4;
    auto result = f.compute();
    check(!result && has(result.diagnostics, "grid_span", "/styles/1/grid_column_span"),
          "A span past the explicit columns must reject without implicit columns");
    f.styles[0].grid_auto_columns = GridTrack{};
    check(bool(f.compute()), "The same span must be accepted with implicit columns");
    f.at(1, 255, 0);
    f.styles[1].grid_column_span = 2;
    result = f.compute();
    check(!result && has(result.diagnostics, "grid_cell", "/styles/1/grid_column"),
          "Implicit columns must stop at 256 columns");

    Fixture bare(1);
    bare.styles[0].grid_columns.clear();
    bare.styles[0].grid_rows = {GridTrack::points(10)};
    result = bare.compute();
    check(!result && has(result.diagnostics, "grid_tracks", "/styles/0/grid_columns"),
          "A Grid without columns, implicit columns or fill columns must reject");
    bare.styles[0].grid_auto_columns = GridTrack::fraction(0);
    bare.styles[0].grid_auto_flow = static_cast<GridAutoFlow>(2);
    result = bare.compute();
    check(!result && has(result.diagnostics, "out_of_range", "/styles/0/grid_auto_columns/value") &&
              has(result.diagnostics, "unknown_value", "/styles/0/grid_auto_flow") &&
              !has(result.diagnostics, "grid_tracks", "/styles/0/grid_columns"),
          "Invalid implicit columns and auto flow must reject at their fields");

    auto fill = Fixture(1);
    fill.styles[0].grid_columns.clear();
    fill.styles[0].grid_fill_columns = GridTrack::points(10);
    fill.styles[0].grid_auto_rows = GridTrack{};
    fill.styles[0].grid_auto_columns = GridTrack{};
    result = fill.compute();
    check(!result && has(result.diagnostics, "grid_tracks", "/styles/0/grid_auto_columns"),
          "Fill columns must not be declared with implicit columns");
}

// A Grid of `children` filling columns of `track`, with implicit content rows and 10-unit column gaps.
Fixture filling(std::size_t children, GridTrack track) {
    Fixture f(children);
    f.styles[0].grid_columns.clear();
    f.styles[0].grid_fill_columns = track;
    f.styles[0].grid_auto_rows = GridTrack::points(20);
    f.styles[0].column_gap = 10;
    return f;
}

void fill_columns() {
    auto f = filling(9, GridTrack::fraction(1, 40));
    auto result = f.layout({200, 200});
    check(result.boxes[4].border_box == Rect{{157.5f, 0}, {42.5f, 20}} &&
              result.boxes[5].border_box.origin == Point{0, 20} && result.boxes[9].border_box.origin == Point{0, 40},
          "Fractional fill columns must repeat as often as their minima and gaps fit, sharing the width");
    result = f.layout({100, 200});
    check(result.boxes[2].border_box == Rect{{55, 0}, {45, 20}} && result.boxes[9].border_box.origin == Point{0, 80},
          "A narrower Grid must reflow into fewer columns and more rows");
    result = f.layout({30, 200});
    check(result.boxes[1].border_box.size.width == 40 && result.boxes[2].border_box.origin == Point{0, 20},
          "A Grid narrower than one column must still have one, at its minimum");

    auto points = filling(4, GridTrack::points(30));
    points.styles[0].column_gap = 0;
    result = points.layout({100, 200});
    check(result.boxes[3].border_box == Rect{{60, 0}, {30, 20}} && result.boxes[4].border_box.origin == Point{0, 20},
          "Points fill columns must keep their size and leave the rest of the width empty");
    points.styles[2].grid_column_span = 5;
    result = points.layout({100, 200});
    check(result.boxes[2].border_box == Rect{{0, 20}, {90, 20}},
          "A span longer than the fill columns must cover all of them on its own row");

    // Measured for its natural width, a fill Grid has one column; at an assigned width it reflows.
    Fixture nested(1);
    UiDocument document;
    document.root.children.resize(1);
    document.root.children[0].children.resize(3);
    nested.tree = take(UiTree::create(document));
    nested.styles.assign(nested.tree->size(), ResolvedStyle{});
    nested.styles[0].align = Align::start;
    nested.styles[1].display = Display::grid;
    nested.styles[1].grid_fill_columns = GridTrack::points(30);
    nested.styles[1].grid_auto_rows = GridTrack::points(10);
    result = nested.layout({100, 200});
    check(result.boxes[1].border_box.size == Size{30, 30}, "A natural-width fill Grid must lay out one column");
    nested.styles[0].align = Align::stretch;
    result = nested.layout({100, 200});
    check(result.boxes[1].border_box.size == Size{100, 10} && result.boxes[4].border_box.origin == Point{60, 0},
          "A stretched fill Grid must measure its rows at its assigned width");
}

void fill_rejection() {
    auto f = filling(2, GridTrack::fraction(1, 40));
    f.styles[0].grid_columns = {GridTrack{}};
    auto result = f.compute();
    check(!result && has(result.diagnostics, "grid_tracks", "/styles/0/grid_columns"),
          "Fill columns must not be declared with explicit columns");
    f.styles[0].grid_columns.clear();
    f.styles[0].grid_auto_rows.reset();
    result = f.compute();
    check(!result && has(result.diagnostics, "grid_tracks", "/styles/0/grid_auto_rows"),
          "Fill columns must come with implicit rows");
    f.styles[0].grid_auto_rows = GridTrack{};
    f.styles[0].grid_fill_columns = GridTrack{};
    result = f.compute();
    check(!result && has(result.diagnostics, "out_of_range", "/styles/0/grid_fill_columns"),
          "A fill column without a positive size must reject");
    f.styles[0].grid_fill_columns = GridTrack::points(10);
    f.styles[2].grid_row = 0;
    result = f.compute();
    check(!result && has(result.diagnostics, "grid_cell", "/styles/2/grid_row"),
          "Children of a fill Grid must not name cells");
    auto many = filling(257, GridTrack::points(1));
    result = many.compute();
    check(!result && has(result.diagnostics, "grid_capacity", "/styles/0"),
          "A fill Grid must hold its children within 256 rows at one column");
}
} // namespace

int main() {
    try {
        explicit_and_automatic_cells();
        implicit_rows();
        rejection();
        fill_columns();
        fill_rejection();
        implicit_columns();
        dense_flow();
        implicit_column_rejection();
        std::cout << "Grid explicit cells, row-only and column-only placement, implicit rows, overlap, bounds and "
                     "capacity rejection, fill columns and their rejection, implicit columns, dense placement and "
                     "their rejection passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
