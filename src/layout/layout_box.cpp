#include <kumihimo/layout/layout_box.hpp>
#include "../detail/checks.hpp"
#include "../detail/grid_placement.hpp"
#include "../detail/layout_pass.hpp"
#include "../detail/modal.hpp"
#include "../detail/width_layout.hpp"
#include <algorithm>
#include <string>

namespace kumihimo {

namespace {
std::vector<Diagnostic> validate_input(const LayoutInput& input, bool check_styles) {
    std::vector<Diagnostic> errors;
    detail::Checker check(errors);
    if (!input.tree) check.error("missing_input", "/tree", "Provide the UiTree to lay out.");
    if (!input.text) check.error("missing_input", "/text", "Provide a TextShaper, e.g. PlaceholderTextShaper.");
    check.size(input.viewport, "/viewport");
    if (input.tree && input.styles.size() != input.tree->size()) {
        check.error("style_count", "/styles",
                    "Provide one resolved style per tree node (" + std::to_string(input.tree->size()) +
                        "), indexed by NodeHandle::index.");
    }
    // A Grid arrangement's tracks and its children's cells; `path` locates the arrangement's own fields.
    const auto grid = [&](std::size_t i, const ResolvedStyle& resolved, const std::string& path) {
        // Fill columns repeat by the assigned width, so children are checked against the fewest, one column.
        const bool fill = resolved.grid_fill_columns.has_value();
        const bool columns_implicit = resolved.grid_auto_columns.has_value();
        if (resolved.grid_columns.empty() && !fill && !columns_implicit)
            check.error("grid_tracks", path + "/grid_columns",
                        "Declare at least one explicit Grid column, grid_auto_columns or grid_fill_columns.");
        if (!resolved.grid_columns.empty() && fill)
            check.error("grid_tracks", path + "/grid_columns", "Declare grid_columns or grid_fill_columns, not both.");
        if (fill && columns_implicit)
            check.error("grid_tracks", path + "/grid_auto_columns",
                        "Declare grid_auto_columns or grid_fill_columns, not both.");
        if (fill && !resolved.grid_auto_rows)
            check.error("grid_tracks", path + "/grid_auto_rows",
                        "Declare grid_auto_rows, since fill columns leave the row count to the Grid's width.");
        const bool implicit = resolved.grid_auto_rows.has_value();
        if (resolved.grid_rows.empty() && !implicit)
            check.error("grid_tracks", path + "/grid_rows",
                        "Declare at least one explicit Grid row, or grid_auto_rows for implicit rows.");
        const auto bounded = [](const std::vector<GridTrack>& tracks, bool empty) {
            return (empty || !tracks.empty()) && tracks.size() <= max_grid_tracks;
        };
        if (!input.tree || input.styles.size() != input.tree->size() ||
            !bounded(resolved.grid_columns, fill || columns_implicit) || !bounded(resolved.grid_rows, implicit) ||
            (fill && (!resolved.grid_columns.empty() || !implicit || columns_implicit)))
            return;
        const std::size_t columns = fill ? 1 : resolved.grid_columns.size();
        std::vector<const ResolvedStyle*> items;
        std::vector<std::uint32_t> placed;
        bool spans = true;
        for (const auto child : input.tree->children({input.tree->root().tree, static_cast<std::uint32_t>(i)})) {
            const auto& item = input.styles[child.index];
            if (item.display == Display::none || item.position == Position::absolute ||
                detail::root_layer(*input.tree->get(child)))
                continue;
            items.push_back(&item);
            placed.push_back(child.index);
            // Zero spans already report through style validation.
            if (item.grid_column_span < 1 || item.grid_row_span < 1) spans = false;
            const auto at = "/styles/" + std::to_string(child.index);
            if (fill && (item.grid_column || item.grid_row)) {
                spans = false;
                check.error("grid_cell", at + (item.grid_column ? "/grid_column" : "/grid_row"),
                            "Name cells only in a Grid with declared columns; fill columns move with its width.");
            }
            if (!fill && !columns_implicit && item.grid_column_span > resolved.grid_columns.size()) {
                spans = false;
                check.error("grid_span", at + "/grid_column_span",
                            "Span at most the parent Grid's explicit columns, or declare grid_auto_columns.");
            }
            if (item.grid_row_span > resolved.grid_rows.size() && !implicit) {
                spans = false;
                check.error("grid_span", at + "/grid_row_span",
                            "Span at most the parent Grid's explicit rows, or declare grid_auto_rows.");
            }
        }
        if (!spans) return;
        const auto placement = detail::place_grid({columns, resolved.grid_rows.size(), columns_implicit, implicit, fill,
                                                   resolved.grid_auto_flow == GridAutoFlow::dense},
                                                  items);
        if (!placement.failed) return;
        const auto at = "/styles/" + std::to_string(placed[*placement.failed]);
        switch (placement.failure) {
            case detail::GridPlacement::Failure::capacity:
                check.error("grid_capacity", path,
                            implicit ? "Leave room for every displayed child within 256 Grid rows."
                                     : "Declare enough free explicit Grid cells for every displayed child and its "
                                       "spans, or grid_auto_rows for implicit rows.");
                break;
            case detail::GridPlacement::Failure::cell:
                check.error("grid_cell", at + (placement.on_row ? "/grid_row" : "/grid_column"),
                            placement.on_row
                                ? (implicit ? "Place the child and its row span within 256 Grid rows."
                                            : "Place the child and its row span within the parent Grid's explicit "
                                              "rows, or declare grid_auto_rows.")
                                : (columns_implicit
                                       ? "Place the child and its column span within 256 Grid columns."
                                       : "Place the child and its column span within the parent Grid's explicit "
                                         "columns, or declare grid_auto_columns."));
                break;
            case detail::GridPlacement::Failure::overlap:
                check.error("grid_overlap", at,
                            "Give the child an area no earlier child with an explicit column and row covers.");
                break;
        }
    };
    for (std::size_t i = 0; i < input.styles.size(); ++i) {
        const auto& resolved = input.styles[i];
        if (check_styles) {
            auto style = validate(resolved, "/styles/" + std::to_string(i));
            errors.insert(errors.end(), style.begin(), style.end());
        }
        if (resolved.display != Display::grid && resolved.width_layouts.empty()) continue;
        const auto path = "/styles/" + std::to_string(i);
        if (resolved.display == Display::grid) grid(i, resolved, path);
        // Each width layout that arranges a Grid is checked as it would place the children.
        for (std::size_t n = 0; n < std::min(resolved.width_layouts.size(), max_width_layouts); ++n) {
            ResolvedStyle arranged = resolved;
            detail::arrange(arranged, resolved, &resolved.width_layouts[n]);
            if (arranged.display == Display::grid) grid(i, arranged, path + "/width_layouts/" + std::to_string(n));
        }
    }
    if (input.tree && !input.scroll_offsets.empty() && input.scroll_offsets.size() != input.tree->size()) {
        check.error("scroll_count", "/scroll_offsets",
                    "Provide no scroll offsets, or one per tree node (" + std::to_string(input.tree->size()) +
                        "), indexed by NodeHandle::index.");
    }
    for (std::size_t i = 0; i < input.scroll_offsets.size(); ++i)
        if (input.scroll_offsets[i] != Point{}) // Most are, and naming each path is what costs.
            check.point(input.scroll_offsets[i], "/scroll_offsets/" + std::to_string(i));
    return errors;
}
} // namespace

std::vector<Diagnostic> validate(const LayoutInput& input) { return validate_input(input, true); }
std::vector<Diagnostic> detail::validate_arrangement(const LayoutInput& input) { return validate_input(input, false); }

} // namespace kumihimo
