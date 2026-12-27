#pragma once

#include <kumihimo/ui/authoring.hpp>
#include <atomic>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace kumihimo::authoring::detail {

inline constexpr std::size_t max_virtual_columns = 64;
inline constexpr std::size_t max_virtual_lines = max_grid_tracks;
inline constexpr std::size_t max_virtual_realized = 1024;
inline constexpr std::size_t max_virtual_table_columns = 4096;
inline constexpr auto no_row = std::numeric_limits<std::size_t>::max();

// A collection's row in preorder, collapsed ones included.
struct LogicalRow {
    const std::string* key;
    const void* item; // Of the type the rows were shared as. Its children are those of the index, not the item's.
    std::size_t depth = 1;
    bool shown = true;     // Not under a collapsed branch.
    bool disabled = false; // By itself or an ancestor; for a DataGrid's row, without anything that takes focus.
    bool branch = false;   // Has children, or some the host did not load.
};

// What lowering needs to know of every row of a collection, found once for each SharedRows. An `item` below is a
// shown row, counted without the hidden ones. The rows are kept in chunks, and their keys in shards, that do not change:
// rows edited from others share all but the ones an edit touches.
class RowIndex {
public:
    std::size_t size() const { return first_rows_.back(); }
    bool empty() const { return size() == 0; }
    LogicalRow row(std::size_t row) const;
    // The row of its logical parent, or no_row.
    std::size_t parent(std::size_t row) const;
    std::optional<std::size_t> find_row(std::string_view key) const;

    std::size_t items() const { return first_items_.back(); }
    std::size_t row_of(std::size_t item) const;
    std::size_t item_of(std::size_t row) const; // Or no_row for a hidden one.
    // The item of an item's logical parent, or its own.
    std::size_t parent_item(std::size_t item) const;
    const std::string& key(std::size_t item) const;
    // The item with this key, unless it is hidden.
    std::optional<std::size_t> find(std::string_view key) const;
    // The nearest item before or after this one that takes focus, or no_row.
    std::size_t stop_before(std::size_t item) const;
    std::size_t stop_after(std::size_t item) const;

    bool cells_match(std::size_t columns) const {
        return empty() || (fewest_cells == columns && most_cells == columns);
    }
    // Whether both show the same items at the same levels and let the same take focus.
    bool same_items(const RowIndex&) const;
    // Whether that is known without comparing the items: one was edited from the other without a change to it, or
    // same_items found it before.
    bool same_order(const RowIndex& other) const { return *order_ == *other.order_; }
    // How many leading items both share without comparing them.
    std::size_t shared_items(const RowIndex&) const;

    std::size_t first_stop = no_row, last_stop = no_row; // Items.
    bool navigable = true;                               // Rows that focus moves along, unlike a VirtualGrid's items.
    // Problems, which each widget reports in its own words.
    bool bad_keys = false, missing_toggle = false, bad_leaf = false, missing_action = false, edited_action = false;
    std::optional<std::string> too_deep; // The first key below max_tree_depth, whose subtree is left out.
    std::size_t fewest_cells = no_row, most_cells = 0;
    // Whether a table row's cell takes focus; null for rows whose cells do not.
    bool (*interactive)(const void* item, std::size_t cell) = nullptr;

private:
    friend class RowEditor;
    struct Row {
        std::shared_ptr<const void> item;
        const std::string* key = nullptr;
        std::uint32_t cells = 0;
        std::uint16_t depth = 1;
        bool shown = true, disabled = false;
        // Of the item itself: whether it is disabled, expanded, names a toggle action and an action, holds children it
        // did not load, and has a cell with both an editor and an action.
        bool off = false, expanded = false, toggles = false, acts = true, unloaded = false, edited_action = false;
        bool parent = false; // Whether rows below it are its children.
    };
    struct Chunk {
        std::uint32_t id = 0; // Where the shards say its keys are.
        std::vector<std::size_t> hashes;
        std::vector<Row> rows;
        // Found once the rows are final.
        std::vector<std::uint16_t> shown; // The place of each shown row.
        std::vector<std::uint16_t> ranks; // How many are shown before each row.
        std::uint16_t least_depth = 0;    // Never more than the least while rows change.
        std::size_t stops = 0;
        bool missing_toggle = false, bad_leaf = false, missing_action = false, edited_action = false;
        std::uint32_t fewest_cells = 0, most_cells = 0;
    };
    // The hash of each key with the chunk that holds it.
    using Shard = std::vector<std::pair<std::size_t, std::uint32_t>>;
    struct Place {
        std::size_t chunk = 0, at = 0;
    };
    static constexpr std::uint32_t no_chunk = std::numeric_limits<std::uint32_t>::max();

    const Row& at(Place place) const { return chunks_[place.chunk]->rows[place.at]; }
    Place place_of_row(std::size_t row) const;
    Place place_of_item(std::size_t item) const;
    std::optional<Place> place(std::string_view key) const;
    std::optional<Place> parent(Place) const;

    std::vector<std::shared_ptr<const Chunk>> chunks_;
    std::vector<std::size_t> first_rows_{0}, first_items_{0}; // Of each chunk, then how many there are.
    std::vector<std::uint32_t> chunk_of_id_;                  // Or no_chunk for an ID that is free.
    std::vector<std::shared_ptr<const Shard>> shards_;        // A power of two, chosen by the hash's low bits.
    // A number for the order of the items, shared by the rows edited without a change to it. Equal numbers mean equal
    // items; same_items gives rows it found equal one number.
    using Order = std::atomic<std::uint64_t>;
    static std::shared_ptr<Order> new_order();
    std::shared_ptr<Order> order_ = new_order();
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
