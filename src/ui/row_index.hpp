#pragma once

#include <kumihimo/ui/authoring.hpp>
#include <cstdint>
#include <limits>
#include <span>
#include <string_view>
#include <unordered_map>

namespace kumihimo::authoring::detail {

inline constexpr std::size_t max_virtual_columns = 64;
inline constexpr std::size_t max_virtual_lines = max_grid_tracks;
inline constexpr std::size_t max_virtual_realized = 1024;
inline constexpr std::size_t max_virtual_table_columns = 4096;
inline constexpr auto no_row = std::numeric_limits<std::size_t>::max();

// A collection's row in preorder, collapsed ones included.
struct LogicalRow {
    const std::string* key;
    const void* item;            // Of the type the rows were shared as.
    std::size_t parent = no_row; // Its logical parent in the same order.
    std::size_t depth = 1;
    bool shown = true;     // Not under a collapsed branch.
    bool disabled = false; // By itself or an ancestor; for a DataGrid's row, without anything that takes focus.
};

// What lowering needs to know of every row of a collection, found once for each SharedRows. An `item` below is a
// shown row, counted without the hidden ones.
struct RowIndex {
    std::shared_ptr<const void> items; // Keeps what the rows point to.
    std::vector<LogicalRow> rows;
    std::vector<std::size_t> shown;   // The row of each item.
    std::vector<std::size_t> lines;   // The item of each row, or no_row.
    std::vector<std::size_t> parents; // The item of each item's logical parent, or its own.
    std::vector<bool> stops;          // Whether each item can take focus.
    std::size_t first_stop = no_row, last_stop = no_row;
    std::unordered_map<std::string_view, std::size_t> by_key; // The row of each key.
    bool navigable = true; // Rows that focus moves along, unlike a VirtualGrid's items.
    // Problems, which each widget reports in its own words.
    bool bad_keys = false, missing_toggle = false, bad_leaf = false, missing_action = false, edited_action = false;
    const std::string* too_deep = nullptr; // The first key below max_tree_depth, whose subtree is left out.
    std::size_t fewest_cells = no_row, most_cells = 0;
    // Whether a table row's cell takes focus; null for rows whose cells do not.
    bool (*interactive)(const void* item, std::size_t cell) = nullptr;

    const std::string& key(std::size_t item) const { return *rows[shown[item]].key; }
    // The item with this key, unless it is hidden.
    std::optional<std::size_t> find(std::string_view key) const {
        const auto found = by_key.find(key);
        if (found == by_key.end() || lines[found->second] == no_row) return std::nullopt;
        return lines[found->second];
    }
    bool cells_match(std::size_t columns) const {
        return rows.empty() || (fewest_cells == columns && most_cells == columns);
    }
    bool same_items(const RowIndex&) const;
};

// The columns of a table with virtual columns, whose widths are known without measuring.
struct TableColumns {
    std::vector<std::string> keys;
    std::vector<double> starts; // Where each column starts in its row, then where the last ends.
    bool named = false;         // Whether the first column names the rows, so that it is always realized.
    float lead = 0, tail = 0;   // The table's padding before and after its rows.

    std::optional<std::size_t> find(std::string_view key) const;
    bool operator==(const TableColumns&) const = default;
};

// The measured heights of a collection's items and where that puts its lines of `across` items. Changing a few heights
// copies only the blocks that hold them, so accepted and candidate presentations share the rest.
class RowHeights {
public:
    // Heights for `rows` in lines of `across` items, taking what `earlier` measured by key.
    static std::shared_ptr<const RowHeights> of(std::shared_ptr<const RowIndex> rows, std::size_t across,
                                                std::shared_ptr<const RowHeights> earlier);
    std::shared_ptr<const RowHeights> with(std::span<const std::pair<std::size_t, float>> measured) const;
    std::optional<float> height(std::size_t item) const;
    std::size_t lines() const { return lines_; }
    // Where a line starts, or for lines(), where another would, with `estimate` for lines that were not measured.
    double top(std::size_t line, double estimate, double gap) const;
    // The last line that starts at or before `position`, or the first.
    std::size_t line_at(double position, double estimate, double gap) const;
    bool operator==(const RowHeights&) const;

private:
    static constexpr std::size_t block_lines = 256;
    struct Block {
        std::vector<float> heights; // By item; negative while not measured.
        double sum = 0;             // Of the measured lines.
        std::size_t measured = 0;   // How many lines are.
    };
    float extent(const Block&, std::size_t line) const; // Of a line of the block; 0 while not measured.
    void add_up(Block&) const;
    std::size_t lines_in(std::size_t block) const { return std::min(block_lines, lines_ - block * block_lines); }
    double extent_of(std::size_t block, double estimate, double gap) const;

    std::shared_ptr<const RowIndex> rows_;
    std::size_t across_ = 1, lines_ = 0;
    std::vector<std::shared_ptr<const Block>> blocks_; // Empty where nothing was measured.
    // Heights of items that are gone, which may return, such as when a branch expands again.
    std::shared_ptr<const std::unordered_map<std::string, float>> gone_;
};

// Arranges a virtual collection's items for `layout`: its columns, line positions, offset and realized lines.
void arrange_virtual(VirtualControl&, VirtualLayout layout);
// The furthest a virtual collection scrolls.
double virtual_end(const VirtualControl&);
// The items focus goes to from the one at `item`, before and after it.
std::vector<std::size_t> virtual_neighbors(const VirtualControl&, std::size_t item);
// The item at `offset` with the offset within its line.
std::optional<VirtualAnchor> virtual_anchor_at(const VirtualControl&, float offset);
// Where a line of an arranged virtual collection starts, or for its number of lines, where another would.
double virtual_top(const VirtualControl&, std::size_t line);
// The last line that starts at or before a scroll offset, or the first.
std::size_t virtual_line(const VirtualControl&, double offset);

} // namespace kumihimo::authoring::detail
