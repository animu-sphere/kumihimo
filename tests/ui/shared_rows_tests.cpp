// Shared rows after edits against the same rows shared anew: their index, what a collection shows of them, and that
// an edit makes only what it touches.
#include <kumihimo/ui/runtime.hpp>
#include "../../src/ui/row_index.hpp"
#include "../check.hpp"
#include <algorithm>
#include <iostream>
#include <random>

using namespace kumihimo;
using namespace kumihimo::authoring;
using kumihimo::test::check;
using kumihimo::test::has;

namespace {
template<class T> T take(Result<T> result) {
    if (!result) throw std::runtime_error(result.diagnostics.front().code + ": " + result.diagnostics.front().message);
    return std::move(*result.value);
}
using Tree = std::vector<TreeTableRow>;
using Rows = SharedRows<TreeTableRow>;
using Index = std::shared_ptr<const authoring::detail::RowIndex>;

const Command toggle("rows.toggle", "Toggle"), pick("rows.pick", "Pick");
TreeTableProps props() {
    TreeTableProps made{.node = {.id = "rows", .style = {.height = Dimension::points(200)}}};
    made.virtual_rows.emplace();
    return made;
}
TreeTableRow leaf(std::string key, std::string text = "x") {
    return {.key = std::move(key), .cells = {{std::move(text)}, {"type"}}, .action = "rows.pick"};
}

// What lowering knows of these rows.
template<class Compose> Index index_of(const Compose& compose) {
    Session session;
    const auto made = take(session.lower(Column({compose()}), ValidationContext{{"rows.pick", "rows.toggle"}}));
    return made.virtuals.at("rows").rows;
}
Index index_of(const Rows& rows) {
    return index_of(
        [&] { return TreeTable("Rows", std::nullopt, {{"name", "Name"}, {"type", "Type"}}, rows, props()); });
}

// A check of every row, which makes its message only when it fails.
template<class Message> void expect(bool holds, Message message) {
    if (!holds) check(false, message());
}
void same(const authoring::detail::RowIndex& a, const authoring::detail::RowIndex& b) {
    check(a.size() == b.size() && a.items() == b.items(), "Edited rows must number as many, shown and hidden");
    check(a.first_stop == b.first_stop && a.last_stop == b.last_stop && a.fewest_cells == b.fewest_cells &&
              a.most_cells == b.most_cells && a.bad_keys == b.bad_keys && a.missing_toggle == b.missing_toggle &&
              a.bad_leaf == b.bad_leaf && a.missing_action == b.missing_action && a.edited_action == b.edited_action,
          "Edited rows must report the same of all rows");
    for (std::size_t i = 0; i < a.size(); ++i) {
        const auto x = a.row(i), y = b.row(i);
        expect(*x.key == *y.key && x.depth == y.depth && x.shown == y.shown && x.disabled == y.disabled &&
                   x.branch == y.branch && a.parent(i) == b.parent(i) && a.item_of(i) == b.item_of(i),
               [&] { return "Row " + *y.key + " must be the same after edits"; });
        expect(static_cast<const TreeTableRow*>(x.item)->cells[0].text ==
                   static_cast<const TreeTableRow*>(y.item)->cells[0].text,
               [&] { return "Row " + *y.key + " must hold the same cells after edits"; });
        check(a.find_row(*y.key) == i && a.find(*y.key) == b.find(*y.key), "Each key must find its row");
    }
    for (std::size_t i = 0; i < a.items(); ++i)
        expect(a.row_of(i) == b.row_of(i) && a.key(i) == b.key(i) && a.parent_item(i) == b.parent_item(i) &&
                   a.stop_before(i) == b.stop_before(i) && a.stop_after(i) == b.stop_after(i),
               [&] { return "Item " + b.key(i) + " must have the same place, parent and neighbors"; });
    check(a.same_items(b) && b.same_items(a), "The same items must compare equal");
}
void same(const Tree& a, const Tree& b) {
    check(a.size() == b.size(), "The listed rows must number as many");
    for (std::size_t i = 0; i < a.size(); ++i) {
        check(a[i].key == b[i].key && a[i].cells[0].text == b[i].cells[0].text && a[i].cells.size() == 2 &&
                  a[i].action == b[i].action && a[i].toggle_action == b[i].toggle_action &&
                  a[i].expanded == b[i].expanded && a[i].disabled == b[i].disabled &&
                  a[i].unloaded_children == b[i].unloaded_children && a[i].arguments == b[i].arguments,
              "The listed rows must be the edited ones");
        same(a[i].children, b[i].children);
    }
}

// A row of a tree that the test keeps as a host would, with where it stands.
struct Found {
    Tree* level;
    std::size_t at, depth;
};
void collect(Tree& level, std::size_t depth, std::vector<Found>& found) {
    for (std::size_t i = 0; i < level.size(); ++i) {
        found.push_back({&level, i, depth});
        collect(level[i].children, depth + 1, found);
    }
}

// Random edits, one and many at a time, on trees small enough for one chunk of rows and large enough for many.
void random_edits() {
    std::mt19937 random(689);
    const auto below = [&](std::size_t end) { return std::size_t{random()} % end; };
    int next = 0;
    std::function<TreeTableRow(std::size_t)> grown = [&](std::size_t rows) {
        auto row = leaf("k" + std::to_string(next++), std::to_string(random() % 100));
        row.disabled = below(12) == 0;
        while (rows > 1) {
            const auto left = rows - 1;
            const auto part = left > 40 ? 1 + below(left) / 2 : std::min(left, 1 + below(3));
            row.children.push_back(grown(part));
            rows -= part;
        }
        row.unloaded_children = row.children.empty() && below(9) == 0;
        if (!row.children.empty() || row.unloaded_children) {
            row.expanded = below(3) > 0;
            row.toggle_action = "rows.toggle";
        }
        return row;
    };
    for (const auto& [size, rounds] :
         {std::pair{3u, 40}, std::pair{40u, 30}, std::pair{900u, 10}, std::pair{2400u, 5}}) {
        Tree model;
        for (int i = 0; i < 3; ++i) model.push_back(grown(1 + size / 3));
        auto rows = share_rows(model);
        for (int round = 0; round < rounds; ++round) {
            const auto before = rows;
            const auto former = index_of(before);
            RowEdits<TreeTableRow> edits;
            const auto count = round % 5 == 4 ? 60 : 1 + round % 3;
            for (int edit = 0; edit < count; ++edit) {
                std::vector<Found> found;
                collect(model, 1, found);
                // Now and then more rows than a chunk holds, while the tree is small enough to look at in Debug.
                const auto fresh = [&] {
                    return grown(found.size() < 1500 && below(20) == 0 ? 900 : 1 + below(6));
                };
                if (found.empty()) {
                    model.push_back(fresh());
                    edits.append(model.back());
                    continue;
                }
                const auto [level, at, depth] = found[below(found.size())];
                auto& row = (*level)[at];
                const auto key = row.key;
                // The parent of a last child that goes becomes a leaf, as a host would have it.
                const auto leave = [&] {
                    if (depth == 1 || !level->empty()) return;
                    for (const auto& [other, i, d] : found)
                        if (&(*other)[i].children == level) {
                            auto& parent = (*other)[i];
                            parent.expanded = false;
                            parent.toggle_action.clear();
                            parent.unloaded_children = false;
                            edits.set(parent.key, parent);
                            return;
                        }
                };
                switch (below(8)) {
                    case 0: { // Another text, or key.
                        if (below(2)) row.key = "k" + std::to_string(next++);
                        row.cells[0].text = "t" + std::to_string(next++);
                        auto alone = row;
                        alone.children.clear();
                        edits.set(key, alone);
                        break;
                    }
                    case 1: { // A branch that opens or closes, or a row that is disabled or not.
                        if (row.children.empty() || below(3) == 0)
                            row.disabled = !row.disabled;
                        else
                            row.expanded = !row.expanded;
                        auto alone = row;
                        alone.children.clear();
                        edits.set(key, alone);
                        break;
                    }
                    case 2: {
                        auto made = fresh();
                        if (below(2)) made.key = key;
                        edits.replace(key, made);
                        row = std::move(made);
                        break;
                    }
                    case 3: {
                        auto made = fresh();
                        edits.insert_before(key, made);
                        level->insert(level->begin() + std::ptrdiff_t(at), std::move(made));
                        break;
                    }
                    case 4: {
                        auto made = fresh();
                        edits.insert_after(key, made);
                        level->insert(level->begin() + std::ptrdiff_t(at) + 1, std::move(made));
                        break;
                    }
                    case 5: {
                        auto made = fresh();
                        if (row.children.empty()) {
                            row.toggle_action = "rows.toggle";
                            row.unloaded_children = false;
                            edits.set(key, row);
                        }
                        edits.append_to(key, made);
                        row.children.push_back(std::move(made));
                        break;
                    }
                    case 6: {
                        auto made = fresh();
                        edits.append(made);
                        model.push_back(std::move(made));
                        break;
                    }
                    default:
                        edits.remove(key);
                        level->erase(level->begin() + std::ptrdiff_t(at));
                        leave();
                }
            }
            rows = take(edit_rows(rows, std::move(edits)));
            const auto anew = share_rows(model);
            const auto edited = index_of(rows);
            same(*edited, *index_of(anew));
            same(*rows, model);
            check(selectable_keys(rows) == selectable_keys(model), "The keys that take focus must be the same");
            check(edited->same_items(*former) == index_of(anew)->same_items(*index_of(share_rows(*before))),
                  "Edited rows must differ from the former ones as the same rows shared anew do");
        }
    }
}

// One change among many rows leaves the others as they are, in memory as well.
void untouched_rows() {
    TreeTableRow root = leaf("root");
    root.expanded = true;
    root.toggle_action = "rows.toggle";
    for (int i = 0; i < 20000; ++i) root.children.push_back(leaf("row" + std::to_string(i)));
    const auto rows = share_rows(Tree{root});
    const auto before = index_of(rows);
    RowEdits<TreeTableRow> edits;
    edits.set("row9000", leaf("row9000", "changed"));
    const auto text = index_of(take(edit_rows(rows, edits)));
    check(text->same_order(*before) && text->shared_items(*before) >= 8000 && text->shared_items(*before) <= 9001,
          "Another text must keep the order and the rows before its own");
    // Rows shared anew that show the same are compared once, and what is edited from them is not compared again.
    const auto again = share_rows(Tree{root});
    check(!index_of(again)->same_order(*before) && index_of(again)->same_items(*before) &&
              index_of(take(edit_rows(again, edits)))->same_order(*before),
          "Rows found to show the same must stay known to");
    edits.remove("row12000");
    edits.insert_after("row100", leaf("new"));
    const auto after = index_of(take(edit_rows(rows, edits)));
    std::size_t kept = 0;
    for (std::size_t i = 0; i < after->size(); ++i) {
        const auto row = after->row(i);
        const auto former = before->find_row(*row.key);
        kept += former && before->row(*former).item == row.item;
    }
    check(after->size() == 20001 && kept == 19999 && !after->same_order(*before),
          "Only the changed and the new row may be made");
    // Many removals leave no more chunks than the rest needs: the rows still number and find right.
    RowEdits<TreeTableRow> most;
    for (int i = 0; i < 20000; ++i)
        if (i % 100) most.remove("row" + std::to_string(i));
    const auto few = index_of(take(edit_rows(rows, most)));
    check(few->size() == 201 && few->find("row19900") == 200 && few->key(1) == "row0", "Few rows may stay of many");
    // Rows that grow far beyond what they were shared as.
    RowEdits<TreeTableRow> grow;
    for (int i = 0; i < 5000; ++i) grow.append(leaf("g" + std::to_string(i)));
    const auto grown = index_of(take(edit_rows(share_rows(Tree{}), grow)));
    check(grown->size() == 5000 && grown->find("g4999") == 4999 && grown->find("g17") == 17, "Rows may start empty");
}

void refused_edits() {
    auto root = leaf("root");
    root.toggle_action = "rows.toggle";
    root.children = {leaf("a"), leaf("b")};
    const auto rows = share_rows(Tree{root});
    const auto refused = [&](auto edit, std::string_view code, std::string_view path) {
        RowEdits<TreeTableRow> edits;
        edits.set("a", leaf("a", "first"));
        edit(edits);
        const auto result = edit_rows(rows, std::move(edits));
        check(!result && has(result.diagnostics, code, path), "An edit must be refused as " + std::string(code));
    };
    using Edits = RowEdits<TreeTableRow>;
    refused([](Edits& e) { e.remove("none"); }, "row_unknown", "/edits/1/key");
    refused([](Edits& e) { e.append_to("none", leaf("c")); }, "row_unknown", "/edits/1/key");
    refused([&](Edits& e) { e.set("root", root); }, "row_children", "/edits/1/row/children");
    refused([](Edits& e) { e.set("a", leaf("b")); }, "row_key", "/edits/1/row/key");
    refused([](Edits& e) { e.append(leaf("")); }, "row_key", "/edits/1/row");
    refused([](Edits& e) { e.append(leaf("b")); }, "row_key", "/edits/1/row");
    refused(
        [](Edits& e) {
            auto made = leaf("c");
            made.children = {leaf("d"), leaf("d")};
            e.append(made);
        },
        "row_key", "/edits/1/row");
    refused(
        [](Edits& e) {
            auto made = leaf("deep0");
            for (int i = 1; i < 256; ++i) {
                auto above = leaf("deep" + std::to_string(i));
                above.children.push_back(std::move(made));
                made = std::move(above);
            }
            e.append_to("a", made);
        },
        "tree_depth", "/edits/1/row");
    refused(
        [](Edits& e) {
            e.remove("root");
            e.set("a", leaf("a"));
        },
        "row_unknown", "/edits/2/key");
    // A key is free once its row is gone, also by the same replacement.
    Edits edits;
    edits.remove("a");
    edits.append(leaf("a"));
    auto again = root;
    again.children = {leaf("c"), leaf("b")};
    edits.replace("root", again);
    const auto made = *take(edit_rows(rows, edits));
    check(made.size() == 2 && made[0].children[1].key == "b" && made[1].key == "a", "A freed key may return");
    const auto repeated = share_rows(Tree{leaf("a"), leaf("a")});
    Edits one;
    one.remove("a");
    check(has(edit_rows(repeated, one).diagnostics, "row_key", "/rows"), "Rows with repeated keys take no edits");
    check(take(edit_rows(rows, Edits{})) == rows, "No edits must give the same rows");
}

// The other kinds of rows, which have no levels.
void flat_rows() {
    const auto edited = [](auto item, auto text) {
        using Item = decltype(item("a"));
        const auto rows = share_rows(std::vector<Item>{item("a"), item("b"), item("c")});
        RowEdits<Item> edits;
        edits.set("b", item("B"));
        edits.insert_before("a", item("0"));
        edits.replace("c", item("d"));
        edits.append(item("e"));
        edits.remove("a");
        const auto made = take(edit_rows(rows, std::move(edits)));
        std::string keys;
        for (const auto& row : *made) {
            keys += row.key;
            check(text(row) == row.key, "A row must keep what it holds");
        }
        check(keys == "0Bde" && rows->size() == 3 && (*rows)[1].key == "b", "Flat rows must take the edits in order");
        return made;
    };
    const auto list = edited([](std::string key) { return ListItem{.key = key, .label = key, .action = "rows.pick"}; },
                             [](const ListItem& row) { return row.label; });
    const auto tree = edited(
        [](std::string key) {
            return TreeItem{.key = key,
                            .label = key,
                            .action = "rows.pick",
                            .toggle_action = "rows.toggle",
                            .expanded = true,
                            .disabled = true,
                            .icon = "i",
                            .arguments = {{"n", CommandValue(1.)}},
                            .unloaded_children = true};
        },
        [](const TreeItem& row) {
            check(row.action == "rows.pick" && row.toggle_action == "rows.toggle" && row.expanded && row.disabled &&
                      row.icon == "i" && row.arguments.size() == 1 && row.unloaded_children && row.children.empty(),
                  "A tree item must keep every field");
            return row.label;
        });
    const auto table =
        edited([](std::string key) { return TableRow{key, {key}}; }, [](const TableRow& row) { return row.cells[0]; });
    const auto grid = edited([](std::string key) { return DataGridRow{key, {{key, key == "B" ? "rows.pick" : ""}}}; },
                             [](const DataGridRow& row) { return row.cells[0].text; });
    const auto items =
        edited([](std::string key) { return VirtualItem{key, key}; }, [](const VirtualItem& row) { return row.label; });
    check(selectable_keys(list) == std::vector<std::string>{"0", "B", "d", "e"} && selectable_keys(tree).empty(),
          "The keys that take focus must follow the edits");
    TableProps near{.node = {.id = "rows", .style = {.height = Dimension::points(200)}}};
    near.virtual_rows.emplace();
    const auto cells = index_of([&] { return DataGrid("Rows", {{"name", "Name"}}, grid, near); });
    check(cells->first_stop == 1 && cells->last_stop == 1, "Only the row with a cell that takes focus is a stop");
    check(index_of([&] { return Table("Rows", {{"name", "Name"}}, table, near); })->items() == 4,
          "A Table must take edited rows");
    std::vector<std::size_t> composed;
    const auto cards = index_of([&] {
        return VirtualGrid("Rows", items,
                           [&](std::size_t i) {
                               composed.push_back(i);
                               return Text("Item");
                           },
                           {.node = {.id = "rows", .style = {.height = Dimension::points(200)}}});
    });
    check(cards->items() == 4 && !composed.empty(), "A VirtualGrid must take edited rows");
}

// Two runtimes, one given edited rows and one all rows anew, show the same and keep the same selection, focus, scroll
// position and measured heights.
void in_a_runtime() {
    PlaceholderTextShaper text;
    struct App {
        Runtime app;
        Signal<Rows> rows;
        Signal<std::string> selected;
        App(TextShaper& text, const Tree& tree)
            : app({.viewport = {300, 260}, .text = &text}), rows(app.state("rows", share_rows(tree))),
              selected(app.state("selected", std::string("row40"))) {
            const auto toggled = take(app.command(Command("rows.toggle", "Toggle").run([](Change&) {})));
            take(app.mount([this, toggled] {
                TreeTableProps props{.node = {.id = "rows", .style = {.height = Dimension::points(220)}},
                                     .striped = true};
                props.toggle = toggled;
                props.virtual_rows = VirtualRows{.layout = app.virtual_layout("rows"), .estimate = 24};
                return Column(
                           {TreeTable("Rows", bind(selected),
                                      {{"name", "Name", GridTrack::points(90)}, {"type", "Type"}}, rows.read(), props)})
                    .id("root");
            }));
        }
        std::string focused() const { return app.focused().value_or(""); }
    };
    auto root = leaf("root");
    root.action.clear();
    root.expanded = true;
    for (int i = 0; i < 900; ++i) {
        auto row = leaf("row" + std::to_string(i), i % 7 ? "short" : "a name that wraps over several lines");
        row.action.clear();
        if (i % 50 == 0) {
            row.expanded = i % 100 == 0;
            for (int j = 0; j < 5; ++j) {
                auto child = leaf(row.key + "/" + std::to_string(j));
                child.action.clear();
                row.children.push_back(std::move(child));
            }
        }
        root.children.push_back(std::move(row));
    }
    Tree model{root};
    App edited(text, model), anew(text, model);
    const auto both = [&](auto act, const char* what) {
        act(edited);
        act(anew);
        check(edited.app.frame() == anew.app.frame() && edited.focused() == anew.focused() &&
                  edited.app.scroll("rows")->geometry == anew.app.scroll("rows")->geometry &&
                  edited.selected.read() == anew.selected.read(),
              std::string(what) + " must show the same with edited rows");
    };
    const auto change = [&](RowEdits<TreeTableRow> edits, const char* what) {
        both(
            [&](App& app) {
                take(app.app.update([&](Change& c) {
                    c.set(app.rows, &app == &edited ? take(edit_rows(app.rows.read(), edits)) : share_rows(model));
                }));
            },
            what);
    };
    const auto alone = [](TreeTableRow row) {
        row.children.clear();
        return row;
    };
    both([](App& app) { take(app.app.update([&](Change& c) { c.scroll("rows", {0, 1000}); })); }, "A scroll");
    const auto shown = [&] {
        const auto inspection = edited.app.inspection();
        for (int i = 0; i < 200; ++i)
            for (const auto& element : inspection.elements)
                if (element.id == "rows-item-row" + std::to_string(i) && element.geometry &&
                    element.geometry->border_box.origin.y > 80 && element.geometry->border_box.origin.y < 150)
                    return *element.id;
        return std::string("none");
    }();
    both([&](App& app) { take(app.app.update([&](Change& c) { c.focus(shown); })); }, "Focus");
    check(edited.focused() == shown && edited.app.scroll("rows")->geometry.offset.y > 600,
          "A row in view must take focus");
    auto& rows = model[0].children;
    rows[42].cells[0].text = "now a name that wraps over several lines too";
    RowEdits<TreeTableRow> edits;
    edits.set("row42", rows[42]);
    change(edits, "Another text");
    edits = {};
    const float offset = edited.app.scroll("rows")->geometry.offset.y;
    for (int i = 0; i < 30; ++i) {
        rows.insert(rows.begin(), rows[0]);
        rows[0].children.clear();
        rows[0].expanded = false;
        rows[0].key = "new" + std::to_string(i);
        edits.insert_before(i ? "new" + std::to_string(i - 1) : "row0", rows[0]);
    }
    change(edits, "Rows added before those in view");
    check(edited.app.scroll("rows")->geometry.offset.y > offset + 600, "The leading row must stay in place");
    edits = {};
    std::erase_if(rows, [](const auto& row) { return row.key == "row41" || row.key == "row300"; });
    edits.remove("row41");
    edits.remove("row300");
    change(edits, "Rows that go");
    edits = {};
    const auto branch = std::ranges::find(rows, "row50", &TreeTableRow::key);
    branch->expanded = true;
    edits.set("row50", alone(*branch));
    change(edits, "A branch that opens");
    for (int i = 0; i < 6; ++i)
        both(
            [&](App& app) {
                take(app.app.dispatch({std::chrono::microseconds(2 + i), Navigate{Direction::down}},
                                      CommandSource::keyboard));
            },
            "An arrow");
    both([](App& app) { take(app.app.dispatch({std::chrono::microseconds(9), Activate{}}, CommandSource::keyboard)); },
         "A selection");
    check("rows-item-" + edited.selected.read() == edited.focused(),
          "The focused row must take the selection: " + edited.selected.read() + ", " + edited.focused());
    edits = {};
    model[0].expanded = false;
    edits.set("root", alone(model[0]));
    change(edits, "The branch of all rows that closes");
    edits = {};
    model[0].expanded = true;
    edits.set("root", alone(model[0]));
    change(edits, "The branch of all rows that opens again");
    both([](App& app) { take(app.app.update([&](Change& c) { c.scroll("rows", {0, 1e6f}); })); }, "The end");
}
} // namespace

int main() {
    try {
        random_edits();
        untouched_rows();
        refused_edits();
        flat_rows();
        in_a_runtime();
        std::cout << "Shared rows and their edits passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
