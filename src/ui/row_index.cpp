#include "row_index.hpp"
#include <kumihimo/ui/document.hpp>
#include <algorithm>
#include <bit>
#include <cmath>
#include <functional>
#include <mutex>
#include <set>

namespace kumihimo::authoring {
namespace detail {
namespace {
template<class Item> constexpr bool is_tree = std::is_same_v<Item, TreeItem> || std::is_same_v<Item, TreeTableRow>;
std::size_t hash_of(std::string_view key) { return std::hash<std::string_view>{}(key); }

TreeItem without_children(const TreeItem& item) {
    const auto& [key, label, action, toggle_action, expanded, disabled, children, icon, arguments, unloaded] = item;
    return {key, label, action, toggle_action, expanded, disabled, {}, icon, arguments, unloaded};
}
TreeTableRow without_children(const TreeTableRow& row) {
    const auto& [key, cells, action, toggle_action, expanded, disabled, children, arguments, unloaded] = row;
    return {key, cells, action, toggle_action, expanded, disabled, {}, arguments, unloaded};
}
} // namespace

// Makes an index, of rows given in order or from another index by edits. What it touches of the other is copied once.
class RowEditor {
public:
    RowEditor() = default;
    explicit RowEditor(const RowIndex& from)
        : made_(from), own_(from.chunks_.size()), own_shards_(from.shards_.size()) {}

    template<class Item> static std::shared_ptr<const RowIndex> index(std::shared_ptr<const std::vector<Item>> items) {
        RowEditor editor;
        auto& made = editor.made_;
        made.navigable = !std::is_same_v<Item, VirtualItem>;
        if constexpr (std::is_same_v<Item, DataGridRow> || std::is_same_v<Item, TreeTableRow>)
            made.interactive = [](const void* item, std::size_t cell) {
                const auto& value = static_cast<const Item*>(item)->cells[cell];
                return value.editor || !value.activate.empty();
            };
        editor.walk(items, *items, 1, true, false);
        editor.file();
        return editor.finish();
    }
    template<class Item>
    static Result<std::shared_ptr<const RowIndex>> edit(const RowIndex& from, std::vector<RowEdit<Item>> edits) {
        std::vector<Diagnostic> errors;
        const auto error = [&](const char* code, std::string path, std::string message) {
            errors.push_back({code, Severity::error, std::move(path), std::move(message)});
        };
        if (from.bad_keys) error("row_key", "/rows", "Give the rows unique nonempty keys before editing them.");
        if (from.too_deep) error("tree_depth", "/rows", "The rows go deeper than a tree shows; share them again.");
        if (!errors.empty()) return {std::nullopt, std::move(errors)};
        RowEditor editor(from);
        using Kind = typename RowEdit<Item>::Kind;
        for (std::size_t i = 0; i < edits.size(); ++i) {
            auto& [kind, key, row] = edits[i];
            const auto path = "/edits/" + std::to_string(i);
            std::optional<Place> place;
            if (kind != Kind::append) {
                place = editor.made_.place(key);
                if (!place) {
                    error("row_unknown", path + "/key", "No row has the key '" + key + "' at this edit.");
                    break;
                }
            }
            if (kind == Kind::remove) {
                editor.erase(*place);
                continue;
            }
            if (kind == Kind::set) {
                if constexpr (is_tree<Item>)
                    if (!row->children.empty()) {
                        error("row_children", path + "/row/children",
                              "RowEdits::set keeps the rows below; leave children empty or use replace.");
                        break;
                    }
                if (row->key.empty() || (row->key != key && editor.made_.place(row->key))) {
                    error("row_key", path + "/row/key", "Give the row a unique nonempty key.");
                    break;
                }
                editor.set(*place, describe(std::make_shared<const Item>(std::move(*row))));
                continue;
            }
            // The new rows go before `at`, below `above` if it has a place.
            std::optional<Place> above;
            Place at;
            if (kind == Kind::append_to) {
                above = place;
                at = editor.after(*place);
            } else if (kind == Kind::append) {
                at = editor.end();
            } else {
                above = editor.made_.parent(*place);
                at = kind == Kind::insert_after ? editor.after(*place) : *place;
            }
            std::vector<Row> rows;
            const bool shown = !above || (editor.made_.at(*above).shown && editor.made_.at(*above).expanded);
            const bool disabled = above && editor.made_.at(*above).disabled;
            const std::size_t depth = above ? editor.made_.at(*above).depth + std::size_t{1} : 1;
            if (!flatten(std::move(*row), depth, shown, disabled, rows)) {
                error("tree_depth", path + "/row",
                      "Keep logical tree depth within " + std::to_string(max_tree_depth) + " levels.");
                break;
            }
            const auto going = kind == Kind::replace ? std::optional(editor.after(*place)) : std::nullopt;
            std::set<std::string_view> keys;
            const auto taken = std::ranges::find_if(rows, [&](const Row& added) {
                if (added.key->empty() || !keys.insert(*added.key).second) return true;
                const auto holder = editor.made_.place(*added.key);
                return holder && !(going && !before(*holder, *place) && before(*holder, *going));
            });
            if (taken != rows.end()) {
                error("row_key", path + "/row", "'" + *taken->key + "' is empty or the key of another row.");
                break;
            }
            if (kind == Kind::replace) at = editor.erase(*place);
            editor.insert(at, std::move(rows), above); // What is replaced lies behind `above`.
        }
        if (!errors.empty()) return {std::nullopt, std::move(errors)};
        return {editor.finish(), {}};
    }

    // The rows of an index as `share_rows` takes them.
    template<class Item> static std::vector<Item> items(const RowIndex& index) {
        std::vector<Item> made;
        if constexpr (is_tree<Item>) {
            // Counts the rows of every level first: one that grew would copy its rows with all below them, since an item
            // holds a map, which not every standard library moves without a possible throw.
            std::vector<std::size_t> below(index.size() + 1), above{0}; // Children by row, the first level's in front.
            std::size_t number = 0;
            for (const auto& chunk : index.chunks_)
                for (const auto& row : chunk->rows) {
                    above.resize(row.depth);
                    ++below[above.back()];
                    above.push_back(++number);
                }
            made.reserve(below[0]);
            number = 0;
            std::vector<std::vector<Item>*> levels{&made};
            for (const auto& chunk : index.chunks_)
                for (const auto& row : chunk->rows) {
                    levels.resize(row.depth);
                    auto& level = *levels.back();
                    level.push_back(without_children(*static_cast<const Item*>(row.item.get())));
                    level.back().children.reserve(below[++number]);
                    levels.push_back(&level.back().children);
                }
        } else {
            made.reserve(index.size());
            for (const auto& chunk : index.chunks_)
                for (const auto& row : chunk->rows) made.push_back(*static_cast<const Item*>(row.item.get()));
        }
        return made;
    }

private:
    using Row = RowIndex::Row;
    using Chunk = RowIndex::Chunk;
    using Shard = RowIndex::Shard;
    using Place = RowIndex::Place;
    static constexpr std::size_t chunk_rows = 256, most_rows = 2 * chunk_rows, few_rows = chunk_rows / 4;
    static constexpr std::size_t shard_keys = 32;

    static bool before(Place a, Place b) { return a.chunk != b.chunk ? a.chunk < b.chunk : a.at < b.at; }

    template<class Item> static Row describe(std::shared_ptr<const Item> item) {
        Row row;
        const auto& value = *item;
        row.key = &value.key;
        if constexpr (std::is_same_v<Item, ListItem>) row.off = value.disabled;
        if constexpr (std::is_same_v<Item, TableRow>) row.cells = static_cast<std::uint32_t>(value.cells.size());
        if constexpr (std::is_same_v<Item, DataGridRow> || std::is_same_v<Item, TreeTableRow>) {
            row.cells = static_cast<std::uint32_t>(value.cells.size());
            bool interactive = false;
            for (const auto& cell : value.cells) {
                interactive = interactive || cell.editor || !cell.activate.empty();
                row.edited_action = row.edited_action || (cell.editor && !cell.activate.empty());
            }
            if constexpr (std::is_same_v<Item, DataGridRow>) row.off = !interactive;
        }
        if constexpr (std::is_same_v<Item, TreeTableRow>) row.acts = !value.action.empty();
        if constexpr (is_tree<Item>) {
            row.off = value.disabled;
            row.expanded = value.expanded;
            row.toggles = !value.toggle_action.empty();
            row.unloaded = value.unloaded_children;
            row.parent = !value.children.empty();
        }
        row.item = std::move(item);
        return row;
    }
    // The rows of an item and those below it, each with an item of its own. False when they go too deep.
    template<class Item>
    static bool flatten(Item item, std::size_t depth, bool shown, bool disabled, std::vector<Row>& rows) {
        if (depth > max_tree_depth) return false;
        if constexpr (is_tree<Item>) {
            auto children = std::exchange(item.children, {});
            auto row = describe(std::make_shared<const Item>(std::move(item)));
            row.parent = !children.empty();
            row.depth = static_cast<std::uint16_t>(depth);
            row.shown = shown;
            row.disabled = disabled = disabled || row.off;
            shown = shown && row.expanded;
            rows.push_back(std::move(row));
            for (auto& child : children)
                if (!flatten(std::move(child), depth + 1, shown, disabled, rows)) return false;
        } else {
            rows.push_back(describe(std::make_shared<const Item>(std::move(item))));
            rows.back().disabled = rows.back().off;
        }
        return true;
    }

    // Adds the rows of a vector, which `root` keeps.
    template<class Item>
    void walk(const std::shared_ptr<const std::vector<Item>>& root, const std::vector<Item>& level, std::size_t depth,
              bool shown, bool disabled) {
        if (level.empty()) return;
        if (depth > max_tree_depth) {
            if (!made_.too_deep) made_.too_deep = level.front().key;
            return;
        }
        for (const auto& item : level) {
            auto row = describe(std::shared_ptr<const Item>(root, &item));
            row.depth = static_cast<std::uint16_t>(depth);
            row.shown = shown;
            row.disabled = disabled || row.off;
            const bool below = shown && row.expanded, off = row.disabled;
            if (own_.empty() || own_.back()->rows.size() == chunk_rows) add_chunk(own_.size());
            auto& chunk = *own_.back();
            chunk.hashes.push_back(hash_of(item.key));
            chunk.rows.push_back(std::move(row));
            if constexpr (is_tree<Item>) walk(root, item.children, depth + 1, below, off);
        }
    }
    // Files every key in new shards.
    void file() {
        std::size_t count = 0;
        for (const auto& chunk : made_.chunks_) count += chunk->rows.size();
        const auto shards = std::bit_ceil(count / shard_keys + 1);
        std::vector<std::uint32_t> sizes(shards);
        for (const auto& chunk : made_.chunks_)
            for (const auto hash : chunk->hashes) ++sizes[hash & (shards - 1)];
        made_.shards_.resize(shards);
        own_shards_.resize(shards);
        for (std::size_t i = 0; i < shards; ++i) {
            own_shards_[i] = std::make_shared<Shard>();
            own_shards_[i]->reserve(sizes[i]);
            made_.shards_[i] = own_shards_[i];
        }
        for (const auto& chunk : made_.chunks_)
            for (std::size_t i = 0; i < chunk->rows.size(); ++i) {
                if (chunk->rows[i].key->empty()) made_.bad_keys = true;
                own_shards_[chunk->hashes[i] & (shards - 1)]->emplace_back(chunk->hashes[i], chunk->id);
            }
        for (const auto& shard : own_shards_) {
            std::ranges::sort(*shard);
            for (std::size_t i = 1; i < shard->size() && !made_.bad_keys; ++i)
                if ((*shard)[i].first == (*shard)[i - 1].first) made_.bad_keys = repeats((*shard)[i].first, *shard);
        }
    }
    // Whether two rows with this hash have the same key.
    bool repeats(std::size_t hash, const Shard& shard) const {
        std::set<std::string_view> keys;
        std::set<std::uint32_t> seen;
        for (const auto& [filed, id] : shard) {
            if (filed != hash || !seen.insert(id).second) continue;
            const auto& chunk = *made_.chunks_[made_.chunk_of_id_[id]];
            for (std::size_t i = 0; i < chunk.rows.size(); ++i)
                if (chunk.hashes[i] == hash && !keys.insert(*chunk.rows[i].key).second) return true;
        }
        return false;
    }

    Chunk& chunk(std::size_t at) {
        if (!own_[at]) {
            own_[at] = std::make_shared<Chunk>(*made_.chunks_[at]);
            made_.chunks_[at] = own_[at];
        }
        return *own_[at];
    }
    Row& row(Place place) { return chunk(place.chunk).rows[place.at]; }
    Shard& shard(std::size_t hash) {
        const auto at = hash & (made_.shards_.size() - 1);
        if (!own_shards_[at]) {
            own_shards_[at] = std::make_shared<Shard>(*made_.shards_[at]);
            made_.shards_[at] = own_shards_[at];
        }
        return *own_shards_[at];
    }
    void unfile(std::size_t hash, std::uint32_t id) {
        auto& keys = shard(hash);
        const auto found = std::ranges::find(keys, std::pair{hash, id});
        *found = keys.back();
        keys.pop_back();
    }
    Chunk& add_chunk(std::size_t at) {
        auto& ids = made_.chunk_of_id_;
        const auto made = std::make_shared<Chunk>();
        made->least_depth = std::numeric_limits<std::uint16_t>::max();
        const auto free = std::ranges::find(ids, RowIndex::no_chunk);
        made->id = static_cast<std::uint32_t>(free - ids.begin());
        if (free == ids.end()) ids.push_back(RowIndex::no_chunk);
        made_.chunks_.insert(made_.chunks_.begin() + static_cast<std::ptrdiff_t>(at), made);
        own_.insert(own_.begin() + static_cast<std::ptrdiff_t>(at), made);
        renumber(at);
        return *made;
    }
    void drop_chunk(std::size_t at) {
        made_.chunk_of_id_[made_.chunks_[at]->id] = RowIndex::no_chunk;
        made_.chunks_.erase(made_.chunks_.begin() + static_cast<std::ptrdiff_t>(at));
        own_.erase(own_.begin() + static_cast<std::ptrdiff_t>(at));
        renumber(at);
    }
    void renumber(std::size_t from) {
        for (auto i = from; i < made_.chunks_.size(); ++i)
            made_.chunk_of_id_[made_.chunks_[i]->id] = static_cast<std::uint32_t>(i);
    }
    // Moves the rows of a chunk from `begin` on to the end of another.
    void move_rows(std::size_t from, std::size_t begin, std::size_t to) {
        auto& source = chunk(from);
        auto& target = chunk(to);
        for (auto i = begin; i < source.rows.size(); ++i) {
            auto& keys = shard(source.hashes[i]);
            std::ranges::find(keys, std::pair{source.hashes[i], source.id})->second = target.id;
            target.least_depth = std::min(target.least_depth, source.rows[i].depth);
            target.hashes.push_back(source.hashes[i]);
            target.rows.push_back(std::move(source.rows[i]));
        }
        source.hashes.resize(begin);
        source.rows.resize(begin);
    }

    Place end() const {
        if (made_.chunks_.empty()) return {};
        return {made_.chunks_.size() - 1, made_.chunks_.back()->rows.size()};
    }
    // Behind the rows below a row: the next row that is not below it, or the end.
    Place after(Place place) const {
        const auto depth = made_.at(place).depth;
        for (auto at = place.at + 1; place.chunk < made_.chunks_.size(); ++place.chunk, at = 0) {
            const auto& chunk = *made_.chunks_[place.chunk];
            if (at == 0 && chunk.least_depth > depth) continue;
            for (; at < chunk.rows.size(); ++at)
                if (chunk.rows[at].depth <= depth) return {place.chunk, at};
        }
        return end();
    }
    // Whether the row after a row is one below it.
    bool has_children(Place place) const {
        const auto depth = made_.at(place).depth;
        const bool last = place.at + 1 == made_.chunks_[place.chunk]->rows.size();
        if (last && place.chunk + 1 == made_.chunks_.size()) return false;
        return made_.at(last ? Place{place.chunk + 1, 0} : Place{place.chunk, place.at + 1}).depth > depth;
    }

    void insert(Place place, std::vector<Row> rows, std::optional<Place> above) {
        made_.order_ = RowIndex::new_order();
        if (above && !made_.at(*above).parent) row(*above).parent = true;
        if (made_.chunks_.empty()) add_chunk(0);
        auto& into = chunk(place.chunk);
        std::vector<std::size_t> hashes;
        hashes.reserve(rows.size());
        for (const auto& added : rows) {
            hashes.push_back(hash_of(*added.key));
            shard(hashes.back()).emplace_back(hashes.back(), into.id);
            into.least_depth = std::min(into.least_depth, added.depth);
        }
        const auto at = static_cast<std::ptrdiff_t>(place.at);
        into.hashes.insert(into.hashes.begin() + at, hashes.begin(), hashes.end());
        into.rows.insert(into.rows.begin() + at, std::make_move_iterator(rows.begin()),
                         std::make_move_iterator(rows.end()));
        // Full chunks leave their last rows to new ones behind them.
        while (chunk(place.chunk).rows.size() > most_rows) {
            const auto size = chunk(place.chunk).rows.size();
            add_chunk(place.chunk + 1);
            move_rows(place.chunk, size - std::min(chunk_rows, size / 2), place.chunk + 1);
        }
    }
    // Removes a row and those below it. Returns where they were.
    Place erase(Place place) {
        made_.order_ = RowIndex::new_order();
        const auto stop = after(place);
        const auto above = made_.parent(place);
        // From the last chunk back, so that the places before stay.
        for (auto at = stop.chunk + 1; at-- > place.chunk;) {
            const auto begin = at == place.chunk ? place.at : 0;
            const auto end = at == stop.chunk ? stop.at : made_.chunks_[at]->rows.size();
            if (begin == end) continue;
            auto& from = chunk(at);
            for (auto i = begin; i < end; ++i) unfile(from.hashes[i], from.id);
            from.hashes.erase(from.hashes.begin() + static_cast<std::ptrdiff_t>(begin),
                              from.hashes.begin() + static_cast<std::ptrdiff_t>(end));
            from.rows.erase(from.rows.begin() + static_cast<std::ptrdiff_t>(begin),
                            from.rows.begin() + static_cast<std::ptrdiff_t>(end));
            if (from.rows.empty()) drop_chunk(at);
        }
        // A chunk that ended here leaves the place at its end, which is where the next one starts.
        if (place.at == 0 && place.chunk > 0) {
            --place.chunk;
            place.at = made_.chunks_[place.chunk]->rows.size();
        }
        if (above && !has_children(*above)) row(*above).parent = false;
        return place;
    }
    void set(Place place, Row next) {
        const auto& former = made_.at(place);
        next.depth = former.depth;
        next.shown = former.shown;
        next.parent = former.parent;
        const auto above = former.off == next.off ? std::nullopt : made_.parent(place);
        next.disabled = former.off == next.off ? former.disabled : next.off || (above && made_.at(*above).disabled);
        const bool below = next.parent && (former.expanded != next.expanded || former.disabled != next.disabled);
        if (*former.key != *next.key || former.disabled != next.disabled || (below && next.shown))
            made_.order_ = RowIndex::new_order();
        auto& into = chunk(place.chunk);
        if (const auto hash = hash_of(*next.key); hash != into.hashes[place.at]) {
            unfile(into.hashes[place.at], into.id);
            shard(hash).emplace_back(hash, into.id);
            into.hashes[place.at] = hash;
        }
        into.rows[place.at] = std::move(next);
        if (below) refresh(place);
    }
    // Tells the rows below one whether they are shown and disabled.
    void refresh(Place place) {
        struct Level {
            bool shown, disabled;
        };
        const auto level = [](const Row& row) { return Level{row.shown && row.expanded, row.disabled}; };
        const auto& top = made_.at(place);
        const std::size_t depth = top.depth;
        std::vector<Level> levels{level(top)};
        for (auto at = place.at + 1; place.chunk < made_.chunks_.size(); ++place.chunk, at = 0)
            for (; at < made_.chunks_[place.chunk]->rows.size(); ++at) {
                const auto& below = made_.chunks_[place.chunk]->rows[at];
                if (below.depth <= depth) return;
                levels.resize(below.depth - depth);
                const auto [shown, off] = levels.back();
                const bool disabled = off || below.off;
                if (below.shown != shown || below.disabled != disabled) {
                    auto& changed = row({place.chunk, at});
                    changed.shown = shown;
                    changed.disabled = disabled;
                }
                levels.push_back(level(made_.at({place.chunk, at})));
            }
    }

    static void settle(Chunk& chunk) {
        chunk.shown.clear();
        chunk.ranks.clear();
        chunk.ranks.reserve(chunk.rows.size());
        chunk.shown.reserve(chunk.rows.size());
        chunk.least_depth = std::numeric_limits<std::uint16_t>::max();
        chunk.stops = 0;
        chunk.missing_toggle = chunk.bad_leaf = chunk.missing_action = chunk.edited_action = false;
        chunk.fewest_cells = std::numeric_limits<std::uint32_t>::max();
        chunk.most_cells = 0;
        for (std::size_t i = 0; i < chunk.rows.size(); ++i) {
            const auto& row = chunk.rows[i];
            chunk.ranks.push_back(static_cast<std::uint16_t>(chunk.shown.size()));
            if (row.shown) {
                chunk.shown.push_back(static_cast<std::uint16_t>(i));
                chunk.stops += !row.disabled;
            }
            chunk.least_depth = std::min(chunk.least_depth, row.depth);
            if (row.parent || row.unloaded)
                chunk.missing_toggle = chunk.missing_toggle || !row.toggles;
            else
                chunk.bad_leaf = chunk.bad_leaf || row.expanded || row.toggles;
            chunk.missing_action = chunk.missing_action || !row.acts;
            chunk.edited_action = chunk.edited_action || row.edited_action;
            chunk.fewest_cells = std::min(chunk.fewest_cells, row.cells);
            chunk.most_cells = std::max(chunk.most_cells, row.cells);
        }
    }
    std::shared_ptr<const RowIndex> finish() {
        // Small chunks join the ones before them, so that many removals do not leave many chunks.
        for (std::size_t i = own_.size(); i-- > 1;)
            if ((own_[i] || own_[i - 1]) &&
                (made_.chunks_[i]->rows.size() < few_rows || made_.chunks_[i - 1]->rows.size() < few_rows) &&
                made_.chunks_[i]->rows.size() + made_.chunks_[i - 1]->rows.size() <= chunk_rows) {
                move_rows(i, 0, i - 1);
                drop_chunk(i);
            }
        made_.first_rows_.assign(1, 0);
        made_.first_items_.assign(1, 0);
        made_.first_stop = made_.last_stop = no_row;
        made_.missing_toggle = made_.bad_leaf = made_.missing_action = made_.edited_action = false;
        made_.fewest_cells = no_row;
        made_.most_cells = 0;
        for (std::size_t i = 0; i < own_.size(); ++i) {
            if (own_[i]) settle(*own_[i]);
            const auto& chunk = *made_.chunks_[i];
            if (chunk.stops) {
                const auto stop = [&](std::uint16_t at) { return !chunk.rows[at].disabled; };
                const auto first = std::ranges::find_if(chunk.shown, stop) - chunk.shown.begin();
                const auto last = std::ranges::find_if(chunk.shown.rbegin(), chunk.shown.rend(), stop).base() - 1 -
                                  chunk.shown.begin();
                if (made_.first_stop == no_row)
                    made_.first_stop = made_.first_items_.back() + static_cast<std::size_t>(first);
                made_.last_stop = made_.first_items_.back() + static_cast<std::size_t>(last);
            }
            made_.first_rows_.push_back(made_.first_rows_.back() + chunk.rows.size());
            made_.first_items_.push_back(made_.first_items_.back() + chunk.shown.size());
            made_.missing_toggle = made_.missing_toggle || chunk.missing_toggle;
            made_.bad_leaf = made_.bad_leaf || chunk.bad_leaf;
            made_.missing_action = made_.missing_action || chunk.missing_action;
            made_.edited_action = made_.edited_action || chunk.edited_action;
            made_.fewest_cells = std::min<std::size_t>(made_.fewest_cells, chunk.fewest_cells);
            made_.most_cells = std::max<std::size_t>(made_.most_cells, chunk.most_cells);
        }
        // Shards that rows filled far beyond what they were made for are made again.
        if (made_.size() > made_.shards_.size() * shard_keys * 4) file();
        return std::make_shared<const RowIndex>(std::move(made_));
    }

    RowIndex made_;
    // What this editor made of the index's parts and may change; null where it is another index's.
    std::vector<std::shared_ptr<Chunk>> own_;
    std::vector<std::shared_ptr<Shard>> own_shards_;
};

std::shared_ptr<RowIndex::Order> RowIndex::new_order() {
    static Order last{0};
    return std::make_shared<Order>(++last);
}
RowIndex::Place RowIndex::place_of_row(std::size_t row) const {
    const auto chunk = static_cast<std::size_t>(std::ranges::upper_bound(first_rows_, row) - first_rows_.begin()) - 1;
    return {chunk, row - first_rows_[chunk]};
}
RowIndex::Place RowIndex::place_of_item(std::size_t item) const {
    const auto chunk =
        static_cast<std::size_t>(std::ranges::upper_bound(first_items_, item) - first_items_.begin()) - 1;
    return {chunk, chunks_[chunk]->shown[item - first_items_[chunk]]};
}
std::optional<RowIndex::Place> RowIndex::place(std::string_view key) const {
    if (shards_.empty()) return std::nullopt;
    const auto hash = hash_of(key);
    for (const auto& [filed, id] : *shards_[hash & (shards_.size() - 1)]) {
        if (filed != hash) continue;
        const std::size_t at = chunk_of_id_[id];
        const auto& chunk = *chunks_[at];
        for (auto found = std::ranges::find(chunk.hashes, hash); found != chunk.hashes.end();
             found = std::find(found + 1, chunk.hashes.end(), hash))
            if (const auto i = static_cast<std::size_t>(found - chunk.hashes.begin()); *chunk.rows[i].key == key)
                return Place{at, i};
    }
    return std::nullopt;
}
std::optional<RowIndex::Place> RowIndex::parent(Place place) const {
    const auto depth = at(place).depth;
    if (depth == 1) return std::nullopt;
    for (auto end = place.at;; end = chunks_[--place.chunk]->rows.size()) {
        const auto& chunk = *chunks_[place.chunk];
        if (chunk.least_depth < depth)
            while (end-- > 0)
                if (chunk.rows[end].depth < depth) return Place{place.chunk, end};
    }
}

LogicalRow RowIndex::row(std::size_t row) const {
    const auto& held = at(place_of_row(row));
    return {held.key, held.item.get(), held.depth, held.shown, held.disabled, held.parent || held.unloaded};
}
std::size_t RowIndex::parent(std::size_t row) const {
    const auto above = parent(place_of_row(row));
    return above ? first_rows_[above->chunk] + above->at : no_row;
}
std::optional<std::size_t> RowIndex::find_row(std::string_view key) const {
    const auto found = place(key);
    if (!found) return std::nullopt;
    return first_rows_[found->chunk] + found->at;
}
std::size_t RowIndex::row_of(std::size_t item) const {
    const auto place = place_of_item(item);
    return first_rows_[place.chunk] + place.at;
}
std::size_t RowIndex::item_of(std::size_t row) const {
    const auto place = place_of_row(row);
    return at(place).shown ? first_items_[place.chunk] + chunks_[place.chunk]->ranks[place.at] : no_row;
}
std::size_t RowIndex::parent_item(std::size_t item) const {
    const auto above = parent(place_of_item(item));
    return above ? first_items_[above->chunk] + chunks_[above->chunk]->ranks[above->at] : item;
}
const std::string& RowIndex::key(std::size_t item) const { return *at(place_of_item(item)).key; }
std::optional<std::size_t> RowIndex::find(std::string_view key) const {
    const auto found = place(key);
    if (!found || !at(*found).shown) return std::nullopt;
    return first_items_[found->chunk] + chunks_[found->chunk]->ranks[found->at];
}
std::size_t RowIndex::stop_before(std::size_t item) const {
    if (item == 0) return no_row;
    const auto from = place_of_item(item - 1);
    for (auto chunk = from.chunk + 1; chunk-- > 0;) {
        const auto& held = *chunks_[chunk];
        if (!held.stops) continue;
        for (auto i = chunk == from.chunk ? std::size_t{held.ranks[from.at]} + 1 : held.shown.size(); i-- > 0;)
            if (!held.rows[held.shown[i]].disabled) return first_items_[chunk] + i;
    }
    return no_row;
}
std::size_t RowIndex::stop_after(std::size_t item) const {
    if (item + 1 >= items()) return no_row;
    const auto from = place_of_item(item + 1);
    for (auto chunk = from.chunk; chunk < chunks_.size(); ++chunk) {
        const auto& held = *chunks_[chunk];
        if (!held.stops) continue;
        for (auto i = chunk == from.chunk ? std::size_t{held.ranks[from.at]} : 0; i < held.shown.size(); ++i)
            if (!held.rows[held.shown[i]].disabled) return first_items_[chunk] + i;
    }
    return no_row;
}
bool RowIndex::same_items(const RowIndex& other) const {
    if (this == &other || same_order(other)) return true;
    if (items() != other.items()) return false;
    // The level of every shown row tells its parent among those before it.
    std::size_t i = 0, j = 0; // Chunks, and the places in what they show.
    std::size_t a = 0, b = 0;
    while (i < chunks_.size() && j < other.chunks_.size()) {
        const auto &one = *chunks_[i], &two = *other.chunks_[j];
        if ((a == 0 && b == 0 && &one == &two) || (a == one.shown.size() && b == two.shown.size())) {
            ++i, ++j;
            a = b = 0;
        } else if (a == one.shown.size()) {
            ++i;
            a = 0;
        } else if (b == two.shown.size()) {
            ++j;
            b = 0;
        } else {
            const auto &x = one.rows[one.shown[a++]], &y = two.rows[two.shown[b++]];
            if (x.depth != y.depth || x.disabled != y.disabled || *x.key != *y.key) return false;
        }
    }
    // An accepted presentation keeps the rows it was composed from while later ones show the same, so that rows edited
    // from those would be compared with it in full each time.
    order_->store(*other.order_);
    return true;
}
std::size_t RowIndex::shared_items(const RowIndex& other) const {
    std::size_t i = 0;
    while (i < chunks_.size() && i < other.chunks_.size() && chunks_[i] == other.chunks_[i]) ++i;
    return first_items_[i];
}

// The rows of a SharedRows, as its host gave them or as an index edited from another's.
template<class Item> struct RowStore {
    std::once_flag listed, indexed;
    std::shared_ptr<const std::vector<Item>> items; // Made when it is asked for from an edited index.
    std::shared_ptr<const RowIndex> index;
};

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
    const auto count = rows->items();
    made->rows_ = std::move(rows);
    made->across_ = across;
    made->lines_ = (count + across - 1) / across;
    made->blocks_.resize((made->lines_ + block_lines - 1) / block_lines);
    if (!earlier) return made;
    const auto& index = *made->rows_;
    if (earlier->across_ == across && index.same_order(*earlier->rows_)) {
        made->blocks_ = earlier->blocks_;
        made->gone_ = earlier->gone_;
        return made;
    }
    // Blocks of leading items that both rows share stay as they are.
    std::size_t kept = 0;
    if (earlier->across_ == across)
        kept = std::min(index.shared_items(*earlier->rows_) / (block_lines * across), made->blocks_.size());
    std::copy_n(earlier->blocks_.begin(), kept, made->blocks_.begin());
    std::vector<std::pair<std::size_t, float>> known;
    std::unordered_map<std::string, float> gone;
    const auto place = [&](const std::string& key, float height) {
        if (const auto item = index.find(key))
            known.emplace_back(*item, height);
        else
            gone.emplace(key, height);
    };
    for (std::size_t block = kept; block < earlier->blocks_.size(); ++block)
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
            if (block->heights.empty()) block->heights.assign(std::min(held, rows_->items() - at * held), -1.f);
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
    auto store = std::make_shared<detail::RowStore<Item>>();
    store->items = std::make_shared<const std::vector<Item>>(std::move(rows));
    return {SharedRows<Item>::Made::made, std::move(store)};
}

template<class Item> const std::vector<Item>& SharedRows<Item>::operator*() const {
    std::call_once(store_->listed, [&] {
        if (!store_->items)
            store_->items =
                std::make_shared<const std::vector<Item>>(detail::RowEditor::template items<Item>(*store_->index));
    });
    return *store_->items;
}

template<class Item> std::shared_ptr<const detail::RowIndex> SharedRows<Item>::index() const {
    std::call_once(store_->indexed, [&] {
        if (!store_->index) store_->index = detail::RowEditor::index(store_->items);
    });
    return store_->index;
}

template<class Item> Result<SharedRows<Item>> edit_rows(const SharedRows<Item>& rows, RowEdits<Item> edits) {
    if (edits.list_.empty()) return {rows, {}};
    auto index = detail::RowEditor::edit(*rows.index(), std::move(edits.list_));
    if (!index) return {std::nullopt, std::move(index.diagnostics)};
    auto store = std::make_shared<detail::RowStore<Item>>();
    store->index = std::move(*index.value);
    return {SharedRows<Item>(SharedRows<Item>::Made::made, std::move(store)), {}};
}

template<class Item> std::vector<std::string> selectable_keys(const SharedRows<Item>& rows) {
    const auto index = rows.index();
    std::vector<std::string> keys;
    for (auto item = index->first_stop; item != detail::no_row; item = index->stop_after(item))
        keys.push_back(index->key(item));
    return keys;
}
template std::vector<std::string> selectable_keys(const SharedRows<ListItem>&);
template std::vector<std::string> selectable_keys(const SharedRows<TreeItem>&);
template std::vector<std::string> selectable_keys(const SharedRows<TreeTableRow>&);

template class SharedRows<ListItem>;
template SharedRows<ListItem> share_rows(std::vector<ListItem>);
template Result<SharedRows<ListItem>> edit_rows(const SharedRows<ListItem>&, RowEdits<ListItem>);
template class SharedRows<TreeItem>;
template SharedRows<TreeItem> share_rows(std::vector<TreeItem>);
template Result<SharedRows<TreeItem>> edit_rows(const SharedRows<TreeItem>&, RowEdits<TreeItem>);
template class SharedRows<TableRow>;
template SharedRows<TableRow> share_rows(std::vector<TableRow>);
template Result<SharedRows<TableRow>> edit_rows(const SharedRows<TableRow>&, RowEdits<TableRow>);
template class SharedRows<DataGridRow>;
template SharedRows<DataGridRow> share_rows(std::vector<DataGridRow>);
template Result<SharedRows<DataGridRow>> edit_rows(const SharedRows<DataGridRow>&, RowEdits<DataGridRow>);
template class SharedRows<TreeTableRow>;
template SharedRows<TreeTableRow> share_rows(std::vector<TreeTableRow>);
template Result<SharedRows<TreeTableRow>> edit_rows(const SharedRows<TreeTableRow>&, RowEdits<TreeTableRow>);
template class SharedRows<VirtualItem>;
template SharedRows<VirtualItem> share_rows(std::vector<VirtualItem>);
template Result<SharedRows<VirtualItem>> edit_rows(const SharedRows<VirtualItem>&, RowEdits<VirtualItem>);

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
            const auto* item = rows.row(row).item;
            for (auto i = begin; i < end; ++i)
                if (const auto column = backward ? begin + end - 1 - i : i; rows.interactive(item, column)) {
                    columns.insert(column);
                    return;
                }
        };
        for (const auto& key : from.pinned) {
            const auto row = rows.find_row(key);
            if (!row) continue;
            find(*row, 0, count, false);
            find(*row, 0, count, true);
            if (!held) continue;
            find(*row, 0, *held, true);
            find(*row, *held, *held + 1, false);
            find(*row, *held + 1, count, false);
        }
        if (rows.first_stop != detail::no_row) {
            find(rows.row_of(rows.first_stop), 0, count, false);
            find(rows.row_of(rows.last_stop), 0, count, true);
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
            for (auto parent = rows.parent_item(line); lines.insert(parent).second;) parent = rows.parent_item(parent);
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
    const auto count = control.rows->items();
    if (!control.rows->navigable) {
        // The lines before and after hold what focus goes to, in any column.
        const auto line = item / control.across;
        if (line > 0) found.push_back((line - 1) * control.across);
        if ((line + 1) * control.across < count) found.push_back((line + 1) * control.across);
        return found;
    }
    if (control.disabled) return found;
    for (const auto stop : {control.rows->stop_before(item), control.rows->stop_after(item)})
        if (stop != no_row) found.push_back(stop);
    return found;
}

std::size_t detail::virtual_line(const VirtualControl& control, double offset) {
    return control.layout.heights->line_at(offset - control.lead - control.layout.header, control.estimate,
                                           control.row_gap);
}

std::optional<VirtualAnchor> detail::virtual_anchor_at(const VirtualControl& control, float offset) {
    if (control.rows->items() == 0) return std::nullopt;
    const auto line = virtual_line(control, offset);
    return VirtualAnchor{control.rows->key(line * control.across),
                         static_cast<float>(offset - virtual_top(control, line))};
}

} // namespace kumihimo::authoring
