#include "row_index.hpp"
#include <kumihimo/ui/document.hpp>
#include <algorithm>
#include <cmath>
#include <mutex>
#include <set>

namespace kumihimo::authoring {
namespace detail {
namespace {

// Adds rows to an index in preorder.
struct Builder {
    RowIndex index;

    std::size_t add(const std::string& key, const void* item, std::size_t parent, std::size_t depth, bool shown,
                    bool disabled) {
        const auto row = index.rows.size();
        if (key.empty() || !index.by_key.emplace(key, row).second) index.bad_keys = true;
        index.rows.push_back({&key, item, parent, depth, shown, disabled});
        index.lines.push_back(shown ? index.shown.size() : no_row);
        if (!shown) return row;
        const auto line = index.shown.size();
        index.shown.push_back(row);
        index.parents.push_back(parent == no_row ? line : index.lines[parent]);
        index.stops.push_back(!disabled);
        if (!disabled) {
            if (index.first_stop == no_row) index.first_stop = line;
            index.last_stop = line;
        }
        return row;
    }
    void cells(std::size_t count) {
        index.fewest_cells = std::min(index.fewest_cells, count);
        index.most_cells = std::max(index.most_cells, count);
    }
    // Whether any of the cells takes focus.
    bool cells(const std::vector<DataGridCell>& values) {
        bool interactive = false;
        for (const auto& cell : values) {
            interactive = interactive || cell.editor || !cell.activate.empty();
            if (cell.editor && !cell.activate.empty()) index.edited_action = true;
        }
        cells(values.size());
        return interactive;
    }
    void flat(const ListItem& item) { add(item.key, &item, no_row, 1, true, item.disabled); }
    void flat(const VirtualItem& item) { add(item.key, &item, no_row, 1, true, false); }
    void flat(const TableRow& row) {
        cells(row.cells.size());
        add(row.key, &row, no_row, 1, true, false);
    }
    void flat(const DataGridRow& row) {
        const bool interactive = cells(row.cells);
        add(row.key, &row, no_row, 1, true, !interactive);
    }
    template<class Item>
    void walk(const std::vector<Item>& level, std::size_t parent, std::size_t depth, bool shown, bool disabled) {
        if (level.empty()) return;
        if (depth > max_tree_depth) {
            if (!index.too_deep) index.too_deep = &level.front().key;
            return;
        }
        for (const auto& item : level) {
            if constexpr (std::is_same_v<Item, TreeTableRow>) {
                (void)cells(item.cells);
                if (item.action.empty()) index.missing_action = true;
            }
            if (!item.children.empty() || item.unloaded_children) {
                if (item.toggle_action.empty()) index.missing_toggle = true;
            } else if (item.expanded || !item.toggle_action.empty())
                index.bad_leaf = true;
            const bool off = disabled || item.disabled;
            const auto row = add(item.key, &item, parent, depth, shown, off);
            walk(item.children, row, depth + 1, shown && item.expanded, off);
        }
    }
};

template<class Item> std::shared_ptr<const RowIndex> index_rows(std::shared_ptr<const std::vector<Item>> items) {
    Builder made;
    auto& index = made.index;
    index.rows.reserve(items->size());
    index.lines.reserve(items->size());
    index.shown.reserve(items->size());
    index.parents.reserve(items->size());
    index.by_key.reserve(items->size());
    index.navigable = !std::is_same_v<Item, VirtualItem>;
    if constexpr (std::is_same_v<Item, DataGridRow> || std::is_same_v<Item, TreeTableRow>)
        index.interactive = [](const void* item, std::size_t cell) {
            const auto& value = static_cast<const Item*>(item)->cells[cell];
            return value.editor || !value.activate.empty();
        };
    if constexpr (std::is_same_v<Item, TreeItem> || std::is_same_v<Item, TreeTableRow>)
        made.walk(*items, no_row, 1, true, false);
    else
        for (const auto& item : *items) made.flat(item);
    index.items = std::move(items);
    return std::make_shared<const RowIndex>(std::move(index));
}

} // namespace

struct LazyRowIndex {
    std::once_flag once;
    std::shared_ptr<const RowIndex> index;
};

bool RowIndex::same_items(const RowIndex& other) const {
    if (this == &other) return true;
    if (shown.size() != other.shown.size() || parents != other.parents || stops != other.stops) return false;
    for (std::size_t i = 0; i < shown.size(); ++i)
        if (key(i) != other.key(i)) return false;
    return true;
}

std::optional<std::size_t> TableColumns::find(std::string_view key) const {
    const auto found = std::ranges::find(keys, key);
    if (found == keys.end()) return std::nullopt;
    return static_cast<std::size_t>(found - keys.begin());
}

float RowHeights::extent(const Block& block, std::size_t line) const {
    float extent = 0;
    const auto end = std::min(block.heights.size(), (line + 1) * across_);
    for (auto i = line * across_; i < end; ++i) extent = std::max(extent, block.heights[i]);
    return extent;
}

void RowHeights::add_up(Block& block) const {
    block.sum = 0;
    block.measured = 0;
    for (std::size_t line = 0; line * across_ < block.heights.size(); ++line)
        if (const auto measured = extent(block, line); measured > 0) {
            block.sum += measured;
            ++block.measured;
        }
}

std::shared_ptr<const RowHeights> RowHeights::of(std::shared_ptr<const RowIndex> rows, std::size_t across,
                                                 std::shared_ptr<const RowHeights> earlier) {
    if (earlier && earlier->rows_ == rows && earlier->across_ == across) return earlier;
    auto made = std::make_shared<RowHeights>();
    const auto count = rows->shown.size();
    made->rows_ = std::move(rows);
    made->across_ = across;
    made->lines_ = (count + across - 1) / across;
    made->blocks_.resize((made->lines_ + block_lines - 1) / block_lines);
    if (!earlier) return made;
    const auto& index = *made->rows_;
    std::vector<std::pair<std::size_t, float>> known;
    std::unordered_map<std::string, float> gone;
    const auto place = [&](const std::string& key, float height) {
        if (const auto item = index.find(key))
            known.emplace_back(*item, height);
        else
            gone.emplace(key, height);
    };
    for (std::size_t block = 0; block < earlier->blocks_.size(); ++block)
        if (const auto& held = earlier->blocks_[block])
            for (std::size_t i = 0; i < held->heights.size(); ++i)
                if (held->heights[i] >= 0)
                    place(earlier->rows_->key(block * block_lines * earlier->across_ + i), held->heights[i]);
    if (earlier->gone_)
        for (const auto& [key, height] : *earlier->gone_) place(key, height);
    auto placed = known.empty() ? std::move(made) : std::make_shared<RowHeights>(*made->with(known));
    // Heights of items that are gone leave once they outnumber the ones that are there.
    if (!gone.empty() && gone.size() <= count)
        placed->gone_ = std::make_shared<const std::unordered_map<std::string, float>>(std::move(gone));
    return placed;
}

std::shared_ptr<const RowHeights> RowHeights::with(std::span<const std::pair<std::size_t, float>> measured) const {
    auto made = std::make_shared<RowHeights>(*this);
    const auto held = block_lines * across_;
    std::unordered_map<std::size_t, std::shared_ptr<Block>> changed;
    for (const auto& [item, height] : measured) {
        const auto at = item / held;
        auto& block = changed[at];
        if (!block) {
            block = blocks_[at] ? std::make_shared<Block>(*blocks_[at]) : std::make_shared<Block>();
            if (block->heights.empty()) block->heights.assign(std::min(held, rows_->shown.size() - at * held), -1.f);
        }
        block->heights[item % held] = height;
    }
    for (auto& [at, block] : changed) {
        add_up(*block);
        made->blocks_[at] = std::move(block);
    }
    return made;
}

std::optional<float> RowHeights::height(std::size_t item) const {
    const auto held = block_lines * across_;
    const auto& block = blocks_[item / held];
    if (!block || block->heights[item % held] < 0) return std::nullopt;
    return block->heights[item % held];
}

double RowHeights::extent_of(std::size_t block, double estimate, double gap) const {
    const auto count = static_cast<double>(lines_in(block));
    const auto& held = blocks_[block];
    if (!held) return count * (estimate + gap);
    return held->sum + (count - static_cast<double>(held->measured)) * estimate + count * gap;
}

double RowHeights::top(std::size_t line, double estimate, double gap) const {
    double top = 0;
    const auto last = line / block_lines;
    for (std::size_t block = 0; block < last; ++block) top += extent_of(block, estimate, gap);
    const auto rest = line % block_lines;
    if (!rest) return top;
    if (!blocks_[last]) return top + static_cast<double>(rest) * (estimate + gap);
    for (std::size_t i = 0; i < rest; ++i) {
        const auto measured = extent(*blocks_[last], i);
        top += (measured > 0 ? measured : estimate) + gap;
    }
    return top;
}

std::size_t RowHeights::line_at(double position, double estimate, double gap) const {
    double top = 0;
    std::size_t block = 0;
    for (; block + 1 < blocks_.size(); ++block) {
        const auto next = top + extent_of(block, estimate, gap);
        if (next > position) break;
        top = next;
    }
    if (block >= blocks_.size()) return 0;
    std::size_t line = 0;
    const auto count = lines_in(block);
    if (!blocks_[block]) {
        // The same products as in top(), so that a line's own top finds it.
        const auto step = estimate + gap;
        line = static_cast<std::size_t>(std::clamp((position - top) / step, 0.0, static_cast<double>(count - 1)));
        while (line > 0 && top + static_cast<double>(line) * step > position) --line;
        while (line + 1 < count && top + static_cast<double>(line + 1) * step <= position) ++line;
        return block * block_lines + line;
    }
    for (; line + 1 < count; ++line) {
        const auto measured = extent(*blocks_[block], line);
        top += (measured > 0 ? measured : estimate) + gap;
        if (top > position) break;
    }
    return block * block_lines + line;
}

bool RowHeights::operator==(const RowHeights& other) const {
    if (this == &other) return true;
    if (across_ != other.across_ || lines_ != other.lines_ || !rows_->same_items(*other.rows_)) return false;
    return std::ranges::equal(blocks_, other.blocks_, [](const auto& a, const auto& b) {
        return a == b || (a && b && a->heights == b->heights);
    });
}

} // namespace detail

template<class Item> SharedRows<Item> share_rows(std::vector<Item> rows) {
    return {SharedRows<Item>::Made::made, std::make_shared<const std::vector<Item>>(std::move(rows)),
            std::make_shared<detail::LazyRowIndex>()};
}

template<class Item> std::shared_ptr<const detail::RowIndex> SharedRows<Item>::index() const {
    std::call_once(index_->once, [&] { index_->index = detail::index_rows(items_); });
    return index_->index;
}

template class SharedRows<ListItem>;
template SharedRows<ListItem> share_rows(std::vector<ListItem>);
template class SharedRows<TreeItem>;
template SharedRows<TreeItem> share_rows(std::vector<TreeItem>);
template class SharedRows<TableRow>;
template SharedRows<TableRow> share_rows(std::vector<TableRow>);
template class SharedRows<DataGridRow>;
template SharedRows<DataGridRow> share_rows(std::vector<DataGridRow>);
template class SharedRows<TreeTableRow>;
template SharedRows<TreeTableRow> share_rows(std::vector<TreeTableRow>);
template class SharedRows<VirtualItem>;
template SharedRows<VirtualItem> share_rows(std::vector<VirtualItem>);

bool VirtualLayout::operator==(const VirtualLayout& other) const {
    return viewport == other.viewport && header == other.header && covered == other.covered && offset == other.offset &&
           anchor == other.anchor && requested == other.requested && following == other.following &&
           reveal == other.reveal && pinned == other.pinned && slack == other.slack && offset_x == other.offset_x &&
           reveal_column == other.reveal_column && pinned_columns == other.pinned_columns &&
           (heights == other.heights || (heights && other.heights && *heights == *other.heights));
}

double detail::virtual_top(const VirtualControl& control, std::size_t line) {
    return static_cast<double>(control.lead) + control.layout.header +
           control.layout.heights->top(line, control.estimate, control.row_gap);
}

namespace {
// Chooses the columns that a table with virtual columns realizes for its layout.
void arrange_columns(VirtualControl& control) {
    const auto& table = *control.table;
    const auto& rows = *control.rows;
    const auto& from = control.layout;
    const auto& starts = table.starts;
    const auto count = table.keys.size();
    const double viewport = from.viewport.width;
    const double limit = std::max(0.0, table.lead + starts.back() + table.tail - viewport);
    double offset = from.offset_x;
    if (from.reveal_column)
        if (const auto column = table.find(*from.reveal_column)) {
            const double left = table.lead + starts[*column], right = table.lead + starts[*column + 1];
            if (left < offset || right - left > viewport)
                offset = left;
            else if (right > offset + viewport)
                offset = right - viewport;
        }
    offset = std::clamp(offset, 0.0, limit);
    control.offset_x = static_cast<float>(offset);
    const auto at = [&](double position) {
        const auto after = std::upper_bound(starts.begin(), starts.end() - 1, position - table.lead);
        return static_cast<std::size_t>(std::max<std::ptrdiff_t>(after - starts.begin() - 1, 0));
    };
    std::set<std::size_t> columns;
    const auto first = at(offset), last = at(std::max(offset, offset + viewport - 1e-3));
    for (auto column = first - std::min(first, control.overscan); column < std::min(count, last + control.overscan + 1);
         ++column)
        columns.insert(column);
    if (table.named) columns.insert(0);
    std::optional<std::size_t> held;
    for (const auto& key : from.pinned_columns)
        if (const auto column = table.find(key)) {
            columns.insert(*column);
            if (!held) held = column;
        }
    // Arrows go from the held cell to the nearest one that takes focus on either side, in its row and the rows beside
    // it, and Tab to the first or last of those rows. What takes focus first and last in the table is where Tab enters.
    if (rows.interactive && !control.disabled) {
        const auto find = [&](std::size_t row, std::size_t begin, std::size_t end, bool backward) {
            for (auto i = begin; i < end; ++i)
                if (const auto column = backward ? begin + end - 1 - i : i;
                    rows.interactive(rows.rows[row].item, column)) {
                    columns.insert(column);
                    return;
                }
        };
        for (const auto& key : from.pinned) {
            const auto row = rows.by_key.find(key);
            if (row == rows.by_key.end()) continue;
            find(row->second, 0, count, false);
            find(row->second, 0, count, true);
            if (!held) continue;
            find(row->second, 0, *held, true);
            find(row->second, *held, *held + 1, false);
            find(row->second, *held + 1, count, false);
        }
        if (rows.first_stop != detail::no_row) {
            find(rows.shown[rows.first_stop], 0, count, false);
            find(rows.shown[rows.last_stop], 0, count, true);
        }
    }
    control.realized_columns.assign(columns.begin(), columns.end());
}
} // namespace

void detail::arrange_virtual(VirtualControl& control, VirtualLayout layout) {
    const auto& rows = *control.rows;
    control.across = control.columns;
    if (control.min_item_width > 0) {
        const auto fit = std::floor((static_cast<double>(layout.viewport.width) + control.column_gap) /
                                    (static_cast<double>(control.min_item_width) + control.column_gap));
        control.across = static_cast<std::size_t>(std::clamp(fit, 1.0, static_cast<double>(max_virtual_columns)));
    }
    layout.heights = RowHeights::of(control.rows, control.across, std::move(layout.heights));
    control.lines.clear();
    control.offset = 0;
    control.layout = std::move(layout);
    const auto& from = control.layout;
    if (control.table) arrange_columns(control);
    const auto count = from.heights->lines();
    if (!count) return;
    const auto line_of = [&](std::string_view key) -> std::optional<std::size_t> {
        const auto item = rows.find(key);
        return item ? std::optional(*item / control.across) : std::nullopt;
    };
    const double viewport = from.viewport.height;
    const double limit = virtual_end(control);
    double offset = from.offset;
    if (from.requested && *from.requested < limit) control.layout.following = false;
    if (control.follow_end && from.following)
        offset = limit;
    else if (from.requested)
        offset = *from.requested;
    else if (from.anchor)
        if (const auto line = line_of(from.anchor->key)) offset = virtual_top(control, *line) + from.anchor->offset;
    if (from.reveal)
        if (const auto line = line_of(*from.reveal)) {
            const double top = virtual_top(control, *line), bottom = virtual_top(control, *line + 1) - control.row_gap;
            // A header that leaves no room is no reason to hide the row's top.
            const double covered = from.covered < viewport ? from.covered : 0;
            if (top < offset + covered || bottom - top > viewport - covered)
                offset = top - covered;
            else if (bottom > offset + viewport)
                offset = bottom - viewport;
        }
    offset = std::clamp(offset, 0.0, limit);
    control.offset = static_cast<float>(offset);
    const auto around = control.overscan;
    const auto first = virtual_line(control, offset);
    const auto last = virtual_line(control, std::max(offset, offset + viewport - 1e-3));
    std::set<std::size_t> lines;
    const auto most = rows.navigable ? max_virtual_realized : max_virtual_lines;
    const auto keep = [&](std::size_t begin, std::size_t end) {
        for (auto line = begin; line < std::min(end, count) && lines.size() <= most; ++line) lines.insert(line);
    };
    keep(first > around ? first - around : 0, last + around + from.slack + 1);
    for (const auto& key : from.pinned)
        if (const auto line = line_of(key)) {
            keep(*line, *line + 1);
            for (const auto item : virtual_neighbors(control, *line * control.across))
                keep(item / control.across, item / control.across + 1);
        }
    if (rows.navigable) {
        // Home, End and Left go to rows that may be out of view.
        if (!control.disabled && rows.first_stop != no_row) {
            keep(rows.first_stop, rows.first_stop + 1);
            keep(rows.last_stop, rows.last_stop + 1);
        }
        for (const auto line : control.kept) keep(line, line + 1);
        const std::vector<std::size_t> base(lines.begin(), lines.end());
        for (const auto line : base)
            for (auto parent = rows.parents[line]; lines.insert(parent).second;) parent = rows.parents[parent];
    }
    control.lines.assign(lines.begin(), lines.end());
}

double detail::virtual_end(const VirtualControl& control) {
    const auto count = control.layout.heights->lines();
    return std::max(0.0, virtual_top(control, count) - (count ? control.row_gap : 0.f) + control.tail -
                             control.layout.viewport.height);
}

std::vector<std::size_t> detail::virtual_neighbors(const VirtualControl& control, std::size_t item) {
    std::vector<std::size_t> found;
    const auto count = control.rows->shown.size();
    if (!control.rows->navigable) {
        // The lines before and after hold what focus goes to, in any column.
        const auto line = item / control.across;
        if (line > 0) found.push_back((line - 1) * control.across);
        if ((line + 1) * control.across < count) found.push_back((line + 1) * control.across);
        return found;
    }
    if (control.disabled) return found;
    const auto& stops = control.rows->stops;
    auto before = item, after = item + 1;
    while (before > 0 && !stops[before - 1]) --before;
    while (after < count && !stops[after]) ++after;
    if (before > 0) found.push_back(before - 1);
    if (after < count) found.push_back(after);
    return found;
}

std::size_t detail::virtual_line(const VirtualControl& control, double offset) {
    return control.layout.heights->line_at(offset - control.lead - control.layout.header, control.estimate,
                                           control.row_gap);
}

std::optional<VirtualAnchor> detail::virtual_anchor_at(const VirtualControl& control, float offset) {
    if (control.rows->shown.empty()) return std::nullopt;
    const auto line = virtual_line(control, offset);
    return VirtualAnchor{control.rows->key(line * control.across),
                         static_cast<float>(offset - virtual_top(control, line))};
}

} // namespace kumihimo::authoring
