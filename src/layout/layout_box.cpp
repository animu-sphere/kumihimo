#include <kumihimo/layout/layout_box.hpp>
#include "../detail/checks.hpp"
#include "../detail/grid_placement.hpp"
#include "../detail/modal.hpp"
#include <string>

namespace kumihimo {

std::vector<Diagnostic> validate(const LayoutInput& input) {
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
    for (std::size_t i = 0; i < input.styles.size(); ++i) {
        auto style = validate(input.styles[i], "/styles/" + std::to_string(i));
        errors.insert(errors.end(), style.begin(), style.end());
        const auto& resolved = input.styles[i];
        if (resolved.display != Display::grid) continue;
        const auto path = "/styles/" + std::to_string(i);
        if (resolved.grid_columns.empty())
            check.error("grid_tracks", path + "/grid_columns", "Declare at least one explicit Grid column.");
        const bool implicit = resolved.grid_auto_rows.has_value();
        if (resolved.grid_rows.empty() && !implicit)
            check.error("grid_tracks", path + "/grid_rows",
                        "Declare at least one explicit Grid row, or grid_auto_rows for implicit rows.");
        const auto bounded = [](const std::vector<GridTrack>& tracks, bool empty) {
            return (empty || !tracks.empty()) && tracks.size() <= max_grid_tracks;
        };
        if (!input.tree || input.styles.size() != input.tree->size() || !bounded(resolved.grid_columns, false) ||
            !bounded(resolved.grid_rows, implicit))
            continue;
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
            if (item.grid_column_span > resolved.grid_columns.size()) {
                spans = false;
                check.error("grid_span", at + "/grid_column_span",
                            "Span at most the parent Grid's explicit columns; implicit columns are unsupported.");
            }
            if (item.grid_row_span > resolved.grid_rows.size() && !implicit) {
                spans = false;
                check.error("grid_span", at + "/grid_row_span",
                            "Span at most the parent Grid's explicit rows, or declare grid_auto_rows.");
            }
        }
        if (!spans) continue;
        const auto placement =
            detail::place_grid(resolved.grid_columns.size(), resolved.grid_rows.size(), implicit, items);
        if (!placement.failed) continue;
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
                                : "Place the child and its column span within the parent Grid's explicit columns.");
                break;
            case detail::GridPlacement::Failure::overlap:
                check.error("grid_overlap", at,
                            "Give the child an area no earlier child with an explicit column and row covers.");
                break;
        }
    }
    if (input.tree && !input.scroll_offsets.empty() && input.scroll_offsets.size() != input.tree->size()) {
        check.error("scroll_count", "/scroll_offsets",
                    "Provide no scroll offsets, or one per tree node (" + std::to_string(input.tree->size()) +
                        "), indexed by NodeHandle::index.");
    }
    for (std::size_t i = 0; i < input.scroll_offsets.size(); ++i)
        check.point(input.scroll_offsets[i], "/scroll_offsets/" + std::to_string(i));
    return errors;
}

} // namespace kumihimo
