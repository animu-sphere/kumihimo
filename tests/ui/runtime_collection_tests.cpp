// Collections on the runtime facade: virtual rows, columns and grids, and shared rows, against the same collection
// with every item. The cases run as separate checks, since a whole collection is slow to compose in Debug; name the
// groups to run, or none for all of them.
#include <kumihimo/ui/runtime.hpp>
#include <kumihimo/render/cpu_renderer.hpp>
#include <kumihimo/replay/replay_serialization.hpp>
#include <kumihimo/style/widget_tokens.hpp>
#include "../check.hpp"
#include <algorithm>
#include <iostream>
#include <span>

using namespace kumihimo;
using namespace kumihimo::authoring;
using kumihimo::test::check;
using kumihimo::test::has;
using namespace std::chrono_literals;

namespace {
template<class T> T take(Result<T> result) {
    if (!result) throw std::runtime_error(result.diagnostics.front().code + ": " + result.diagnostics.front().message);
    return std::move(*result.value);
}
constexpr Size viewport{320, 160};

Point center(const Runtime& runtime, std::string_view id) {
    const auto target = take(resolve_target(runtime.inspection(), AuthorIdTarget{std::string(id)}));
    const auto box = runtime.inspection().elements[target.index].geometry->border_box;
    return {box.origin.x + box.size.width / 2, box.origin.y + box.size.height / 2};
}

// A VirtualGrid realizes the items near its viewport and keeps the leading one in place while the ones around it are
// measured, added, removed and arranged in other columns; what shows is what a Grid of every item shows.
void virtual_grid() {
    PlaceholderTextShaper text;
    struct Log {
        Runtime app;
        Signal<std::vector<int>> items;
        bool every, follow;
        float width;
        std::size_t composed = 0;
        Log(TextShaper& text, std::vector<int> first, float width, bool every = false, bool follow = false)
            : app({.viewport = {400, 300}, .text = &text}), items(app.state("items", std::move(first))), every(every),
              follow(follow), width(width) {
            (void)app.command(Command("app.pick", "Pick").run([](Change&) {}));
            take(app.mount([this] {
                const auto shown = items.read();
                const auto content = [this, shown](std::size_t i) {
                    ++composed;
                    const auto name = std::to_string(shown[i]);
                    return Button(name, "app.pick")
                        .id("pick-" + name)
                        .height(Dimension::points(20.f + static_cast<float>(shown[i] * 7 % 5) * 15));
                };
                const Props node{.id = "log", .style = {.height = Dimension::points(240)}};
                std::vector<Element> children{Button("Before", "app.pick").id("before")};
                if (this->every) {
                    std::vector<Element> all;
                    for (std::size_t i = 0; i < shown.size(); ++i)
                        all.push_back(Column({content(i)}).id("log-item-" + std::to_string(shown[i])));
                    auto props = node;
                    props.style.overflow = Overflow::scroll;
                    props.style.grid_fill_columns = std::optional(GridTrack::fraction(1, this->width));
                    props.style.grid_auto_rows = std::optional(GridTrack{});
                    props.style.column_gap = props.style.row_gap = 4.f;
                    children.push_back(Grid(std::move(all), std::move(props)));
                } else {
                    std::vector<VirtualItem> keys;
                    for (const auto item : shown)
                        keys.push_back({std::to_string(item), "Entry " + std::to_string(item)});
                    children.push_back(VirtualGrid("Log", std::move(keys), content,
                                                   {.node = node,
                                                    .layout = app.virtual_layout("log"),
                                                    .min_item_width = this->width,
                                                    .estimate = 30,
                                                    .column_gap = 4,
                                                    .row_gap = 4,
                                                    .follow_end = this->follow}));
                }
                children.push_back(Button("After", "app.pick").id("after"));
                return Column(std::move(children)).id("root");
            }));
        }
        float offset() const { return app.scroll("log")->geometry.offset.y; }
        float end() const {
            const auto box = *app.scroll("log");
            return box.geometry.extent.height - box.viewport.height;
        }
        void scroll(float to) {
            take(app.update([&](Change& c) { c.scroll("log", {0, to}); }));
        }
        std::size_t realized() const {
            std::size_t count = 0;
            for (const auto& element : app.inspection().elements)
                count += element.id && element.id->starts_with("pick-");
            return count;
        }
        // Where a displayed item stands from the viewport's leading edge.
        std::optional<float> at(int item) const {
            std::optional<float> top, box;
            for (const auto& element : app.inspection().elements)
                if (element.id && element.geometry) {
                    if (*element.id == "pick-" + std::to_string(item)) top = element.geometry->border_box.origin.y;
                    if (*element.id == "log") box = element.geometry->border_box.origin.y;
                }
            return top ? std::optional(*top - *box) : std::nullopt;
        }
        // The first item whose box starts in the viewport.
        int leading() const {
            for (const auto item : items.read())
                if (const auto top = at(item); top && *top >= 0) return item;
            return -1;
        }
    };
    const auto numbers = [](int first, int last) {
        std::vector<int> result;
        for (int i = first; i < last; ++i) result.push_back(i);
        return result;
    };
    const auto near = [](std::optional<float> a, std::optional<float> b) { return a && b && std::abs(*a - *b) <= .1f; };
    for (const float width : {400.f, 120.f}) {
        Log grid(text, numbers(0, 240), width), full(text, numbers(0, 240), width, true);
        // Every item measured on the way down, so the whole extent is known.
        for (float y = 0; y < full.end() + 200; y += 200) {
            grid.scroll(y);
            check(grid.realized() < 60, "A VirtualGrid must realize only the items near its viewport");
        }
        check(std::abs(grid.end() - full.end()) < .1f, "A measured VirtualGrid must be as tall as every item stacked");
        for (const float y : {0.f, 333.f, 1777.f, full.end()}) {
            grid.scroll(y);
            full.scroll(y);
            std::size_t seen = 0;
            for (int i = 0; i < 240; ++i) {
                const auto there = full.at(i);
                if (!there || *there < -20 || *there > 240) continue;
                ++seen;
                check(near(grid.at(i), there),
                      "A VirtualGrid must place items where a Grid of every item does: " + std::to_string(i) + " at " +
                          std::to_string(*there) + ", not " + std::to_string(grid.at(i).value_or(-1)));
            }
            check(seen > 2, "The compared items must be in view");
            const auto pixels = [](const Runtime& app) {
                auto list = app.frame(); // Placeholder glyphs have no atlas.
                std::erase_if(list.commands,
                              [](const DrawCommand& command) { return std::holds_alternative<DrawGlyphRun>(command); });
                std::vector<std::uint8_t> target(400 * 300 * 4);
                CpuRenderer renderer;
                renderer.set_target({{400, 300}, target});
                check(renderer.submit({1, {400, 300}, 1}, list).empty(), "The frame submits");
                return target;
            };
            check(pixels(grid.app) == pixels(full.app), "A VirtualGrid must paint what a Grid of every item paints");
        }
    }
    Log log(text, numbers(1000, 6000), 400);
    check(log.composed < 200, "Mounting must compose the items near the viewport, not every one");
    const auto semantic = take(log.app.semantic("log-item-1001"));
    check(semantic.item_position == 2 && semantic.name == "Entry 1001" &&
              take(log.app.semantic("log")).item_count == 5000,
          "Items must say which of how many they are");
    // A far jump lands on lines never measured, and what is there stays while the lines around it are measured.
    log.scroll(50000);
    const auto item = log.leading();
    const auto place = log.at(item);
    check(item > 2000 && place, "A jump must show the items there");
    log.app.frame();
    const auto holds = [&](const char* message) { check(near(log.at(item), place), message); };
    auto more = numbers(0, 6000);
    take(log.app.update([&](Change& c) { c.set(log.items, more); }));
    holds("Items added before the leading one must not move it");
    std::erase_if(more, [&](int i) { return i % 2 && i < item - 1; });
    take(log.app.update([&](Change& c) { c.set(log.items, more); }));
    holds("Items removed before the leading one must not move it");
    take(log.app.resize({300, 260}));
    holds("A resize must keep the leading item in place");
    take(log.app.resize({400, 300}));
    holds("A resize back must keep the leading item in place");
    // Keyboard and gamepad reach the lines beyond the viewport, and focus outlives a scroll away from it.
    take(log.app.update([&](Change& c) {
        c.reveal_item("log", "4000");
        c.focus("pick-4000");
    }));
    const auto focused = [&] { return log.app.focused().value_or(""); };
    check(focused() == "pick-4000", "A change must focus a control in an item it reveals");
    for (int i = 1; i <= 40; ++i) {
        take(log.app.dispatch({std::chrono::microseconds{i}, Navigate{Direction::down, false}},
                              CommandSource::keyboard));
        const auto top = log.at(4000 + i);
        check(focused() == "pick-" + std::to_string(4000 + i) && top && *top >= -.1f && *top < 240,
              "Down must reach each item in order and reveal it: " + focused() + " at " +
                  std::to_string(top.value_or(-1)) + " after " + std::to_string(i));
    }
    log.scroll(0);
    check(log.leading() == 0 && focused() == "pick-4040", "Focus must stay on its item while it is scrolled away");
    take(log.app.dispatch({std::chrono::microseconds{50}, FocusPrevious{}}, CommandSource::keyboard));
    check(focused() == "pick-4039" && log.at(4039), "Shift+Tab must go on from the focused item");
    take(log.app.dispatch({std::chrono::microseconds{60}, Scroll{{200, 100}, {0, 90}}}, CommandSource::pointer));
    check(focused() == "pick-4039", "A wheel must scroll without moving focus");
    const auto missing = log.app.update([](Change& c) { c.reveal_item("log", "none"); });
    check(!missing && missing.diagnostics[0].code == "runtime_virtual_target", "An unknown item must be reported");

    // A log follows its end until the user scrolls away, and again when it is asked to.
    Log tail(text, numbers(0, 100), 400, false, true);
    const auto ends = [&] { return std::abs(tail.offset() - tail.end()) < .1f; };
    const auto add = [&](int count) {
        take(tail.app.update([&](Change& c) { c.set(tail.items, numbers(0, count)); }));
    };
    check(ends() && tail.at(99), "A grid that follows its end must open there");
    add(150);
    check(ends() && tail.at(149), "It must stay there while items are added");
    tail.scroll(tail.offset() - 200);
    const auto read = tail.leading();
    const auto left = tail.at(read);
    add(200);
    check(!ends() && near(tail.at(read), left), "Scrolling away must stop it, with the content in place");
    take(tail.app.update([](Change& c) { c.follow_end("log"); }));
    check(ends() && tail.at(199), "It must follow the end again when asked");
    add(3);
    check(tail.offset() == 0 && tail.at(2), "Fewer items than fit must show from the start");
    add(0);
    check(tail.realized() == 0, "A grid without items must show none");
}

// A ListView or TreeView with virtual rows realizes the ones near its viewport and shows, focuses and moves what one
// that realizes every row does.
void virtual_rows() {
    PlaceholderTextShaper text;
    struct Scene {
        std::vector<std::string> folders;          // Each with six items.
        std::set<std::string, std::less<>> closed; // By folder.
        std::set<std::string, std::less<>> gone;   // By any key.
        std::string selected;
        bool operator==(const Scene&) const = default;
    };
    struct Outline {
        Runtime app;
        Signal<Scene> scene;
        Signal<std::optional<CollectionDrag>> drag;
        std::vector<std::string> moves;
        std::int64_t tick = 0;
        static Scene start() {
            Scene first;
            for (int i = 0; i < 40; ++i) first.folders.push_back("f" + std::to_string(i));
            return first;
        }
        Outline(TextShaper& text, bool tree, bool every)
            : app({.viewport = {300, 300}, .text = &text}), scene(app.state("scene", start())),
              drag(app.state("drag", std::optional<CollectionDrag>{})) {
            take(app.command(Command("app.pick", "Pick")
                                 .parameter({.name = "key", .type = CommandParameterType::string})
                                 .run([this](Change& c) {
                                     auto next = scene.read();
                                     next.selected = std::get<std::string>(c.arguments().at("key"));
                                     c.set(scene, next);
                                 })));
            take(app.command(Command("app.move", "Move")
                                 .parameter({.name = "item", .type = CommandParameterType::object_id})
                                 .parameter({.name = "target", .type = CommandParameterType::object_id})
                                 .parameter({.name = "placement",
                                             .type = CommandParameterType::enumeration,
                                             .choices = {"before", "after"}})
                                 .run([this](Change& c) {
                                     moves.push_back(std::get<CommandObjectId>(c.arguments().at("item")).value +
                                                     " to " +
                                                     std::get<CommandObjectId>(c.arguments().at("target")).value);
                                 })));
            for (int i = 0; i < 40; ++i) {
                const auto key = "f" + std::to_string(i);
                (void)take(app.command(Command("toggle." + key, "Toggle").run([this, key](Change& c) {
                    auto next = scene.read();
                    if (!next.closed.erase(key)) next.closed.insert(key);
                    c.set(scene, next);
                })));
            }
            CommandObjectIds ids;
            for (const auto& folder : scene.read().folders) {
                ids.insert(folder);
                for (int i = 0; i < 6; ++i) ids.insert(folder + "-" + std::to_string(i));
            }
            check(app.objects(ids).empty(), "The rows publish");
            take(app.mount([this, tree, every] {
                const auto now = scene.read();
                std::vector<TreeItem> rows;
                const auto row = [&](const std::string& key, std::size_t i) {
                    // Icons and an explicit break make the heights differ.
                    return TreeItem{.key = key,
                                    .label = i % 5 == 3 ? key + "\nmore" : key,
                                    .action = "app.pick",
                                    .disabled = i % 7 == 2,
                                    .arguments = {{"key", CommandValue(key)}}};
                };
                std::size_t at = 0;
                for (const auto& folder : now.folders) {
                    auto parent = row(folder, at++);
                    for (int i = 0; i < 6; ++i)
                        if (const auto key = folder + "-" + std::to_string(i); !now.gone.contains(key))
                            parent.children.push_back(row(key, at++));
                        else
                            ++at;
                    if (now.gone.contains(folder)) continue;
                    parent.disabled = false;
                    if (tree) {
                        parent.toggle_action = "toggle." + folder;
                        parent.expanded = !now.closed.contains(folder);
                        rows.push_back(std::move(parent));
                    } else {
                        auto children = std::move(parent.children);
                        parent.children.clear();
                        rows.push_back(std::move(parent));
                        std::ranges::move(children, std::back_inserter(rows));
                    }
                }
                CollectionProps props{.node = {.id = "rows",
                                               .style = {.height = Dimension::points(200),
                                                         .border = Edges{1, 1, 1, 1},
                                                         .padding = Edges{9, 5, 13, 5},
                                                         .gap = 3.f}},
                                      .reorder = CollectionReorder{drag, "app.move"},
                                      .striped = true};
                if (!every) props.virtual_rows = VirtualRows{app.virtual_layout("rows"), 20};
                const auto selected = now.selected.empty() ? std::nullopt : std::optional(now.selected);
                std::vector<ListItem> flat;
                if (!tree)
                    for (const auto& item : rows)
                        flat.push_back({.key = item.key,
                                        .label = item.label,
                                        .action = item.action,
                                        .disabled = item.disabled,
                                        .arguments = item.arguments});
                auto view = tree ? TreeView("Rows", selected, std::move(rows), std::move(props))
                                 : ListView("Rows", selected, std::move(flat), std::move(props));
                return Column({std::move(view)}).id("root");
            }));
        }
        InputEvent at(decltype(InputEvent::data) data) { return {std::chrono::microseconds{++tick}, std::move(data)}; }
        std::size_t realized() const {
            return static_cast<std::size_t>(std::ranges::count_if(app.inspection().elements, [](const auto& element) {
                return element.id && element.id->starts_with("rows-item-");
            }));
        }
        float offset() const { return app.scroll("rows")->geometry.offset.y; }
        // The rows in view and where each stands.
        std::vector<std::pair<std::string, float>> shown() const {
            std::vector<std::pair<std::string, float>> result;
            for (const auto& element : app.inspection().elements)
                if (element.id && element.geometry && element.id->starts_with("rows-item-"))
                    if (const auto& box = element.geometry->border_box;
                        box.origin.y + box.size.height > 1 && box.origin.y < 199)
                        result.emplace_back(element.id->substr(10), std::round(box.origin.y * 10) / 10);
            return result;
        }
    };
    const auto pixels = [](const Runtime& app) {
        auto list = app.frame(); // Placeholder glyphs have no atlas.
        std::erase_if(list.commands,
                      [](const DrawCommand& command) { return std::holds_alternative<DrawGlyphRun>(command); });
        std::vector<std::uint8_t> target(300 * 300 * 4);
        CpuRenderer renderer;
        renderer.set_target({{300, 300}, target});
        check(renderer.submit({1, {300, 300}, 1}, list).empty(), "The frame submits");
        return target;
    };
    for (const bool tree : {false, true}) {
        const std::string kind = tree ? "A TreeView" : "A ListView";
        Outline some(text, tree, false), every(text, tree, true);
        const auto alike = [&](const std::string& when) {
            const auto a = some.shown(), b = every.shown();
            std::string detail;
            for (const auto* rows : {&a, &b}) {
                detail += rows == &a ? "; virtual:" : "; every:";
                for (const auto& [key, top] : *rows) detail += " " + key + "@" + std::to_string(top);
            }
            check(a == b && some.app.focused() == every.app.focused(),
                  kind + " with virtual rows must show and focus what one of every row does " + when + ": " +
                      some.app.focused().value_or("none") + " and " + every.app.focused().value_or("none") + detail);
            check(some.realized() < 40, kind + " must realize only the rows near its viewport and focus " + when);
        };
        const auto both = [&](const std::string& when, const auto& act) {
            act(some);
            act(every);
            alike(when);
        };
        const auto scroll = [&](float to) {
            return [to](Outline& o) { take(o.app.update([&](Change& c) { c.scroll("rows", {0, to}); })); };
        };
        // Measuring every row on the way down makes each offset mean the same place in both.
        for (float y = 0; y < 9200; y += 150) scroll(y)(some);
        check(some.app.scroll("rows")->geometry.extent == every.app.scroll("rows")->geometry.extent,
              kind + "'s measured virtual rows must be as tall as every row stacked: " +
                  std::to_string(some.app.scroll("rows")->geometry.extent.height) + " and " +
                  std::to_string(every.app.scroll("rows")->geometry.extent.height));
        for (const float y : {0.f, 777.f, 3210.f, 9000.f}) {
            both("at " + std::to_string(y), scroll(y));
            check(pixels(some.app) == pixels(every.app), kind + " with virtual rows must paint what every row does");
        }
        const auto facts = take(some.app.semantic("rows"));
        check(facts.item_count == 280 && take(some.app.semantic("rows-item-f39")).item_position == 274,
              kind + " must say how many rows it has and which one each is");

        const auto send = [&](auto data) {
            return [data](Outline& o) { take(o.app.dispatch(o.at(data), CommandSource::keyboard)); };
        };
        both("focused", [](Outline& o) {
            take(o.app.update([](Change& c) {
                c.scroll("rows", {0, 0});
                c.focus("rows-item-f0");
            }));
        });
        both("after End", send(KeyDown{Key::end}));
        check(some.app.focused() == "rows-item-f39-5", "End must reach the last row");
        both("after Home", send(KeyDown{Key::home}));
        for (int i = 0; i < 30; ++i) both("after Down " + std::to_string(i), send(Navigate{Direction::down, false}));
        both("after Tab", send(FocusNext{}));
        both("scrolled from the focused row", scroll(5000));
        both("after Up from out of view", send(Navigate{Direction::up, false}));
        // A press selects without moving anything.
        both("selected", send(Activate{}));
        check(!some.scene.read().selected.empty() && some.scene.read() == every.scene.read(), "A row must select");
        // The focused row leaves while it is out of view: focus goes where it does with every row.
        const auto focus = some.app.focused()->substr(10);
        both("away from the focused row", scroll(6000));
        const auto remove = [focus](Outline& o) {
            take(o.app.update([&](Change& c) {
                auto next = o.scene.read();
                next.gone.insert(focus);
                next.selected.clear();
                c.set(o.scene, next);
            }));
        };
        remove(some);
        remove(every);
        check(some.app.focused() == every.app.focused(),
              kind + " must move the focus of a removed row as every row does: " + some.app.focused().value_or("none") +
                  " and " + every.app.focused().value_or("none"));

        // Rows added above the leading one do not move it.
        scroll(3000)(some);
        const auto before = some.shown();
        take(some.app.update([&](Change& c) {
            auto next = some.scene.read();
            next.gone.insert("f1");
            next.gone.insert("f2-3");
            c.set(some.scene, next);
        }));
        check(some.shown() == before, kind + " must keep the rows in view in place when others leave above them");
        // A change reaches a row that is not realized.
        take(some.app.update([](Change& c) {
            c.reveal_item("rows", "f33-3");
            c.focus("rows-item-f33-3");
        }));
        check(some.app.focused() == "rows-item-f33-3" &&
                  std::ranges::any_of(some.shown(), [](const auto& row) { return row.first == "f33-3"; }),
              kind + " must show and focus a row a change reveals");

        // A dragged row stays while its list scrolls under the pointer, and drops where it is released.
        Outline drags(text, tree, false);
        const auto grab = center(drags.app, "rows-label-f0-0");
        take(drags.app.dispatch(drags.at(PointerDown{{1}, grab}), CommandSource::pointer));
        take(drags.app.dispatch(drags.at(PointerMove{{1}, {grab.x, grab.y + 40}}), CommandSource::pointer));
        check(drags.drag.read() && drags.drag.read()->source == "f0-0", "A row must drag");
        take(drags.app.dispatch(drags.at(Scroll{{150, 100}, {0, 3000}}), CommandSource::pointer));
        check(drags.drag.read() && drags.offset() > 2900, "A drag must outlive a scroll away from its row");
        take(drags.app.dispatch(drags.at(PointerMove{{1}, {grab.x, grab.y + 50}}), CommandSource::pointer));
        take(drags.app.dispatch(drags.at(PointerUp{{1}, {grab.x, grab.y + 50}}), CommandSource::pointer));
        check(drags.moves.size() == 1 && drags.moves[0].starts_with("f0-0 to f") &&
                  !drags.moves[0].starts_with("f0-0 to f0"),
              "A row must drop on one that was not realized when the drag began");
    }
    // Collapsing a branch from a row in it leaves focus and the leading edge on the branch.
    Outline outline(text, true, false);
    take(outline.app.update([](Change& c) {
        c.reveal_item("rows", "f20-4");
        c.focus("rows-item-f20-4");
    }));
    take(outline.app.dispatch(outline.at(Navigate{Direction::left, false}), CommandSource::keyboard));
    check(outline.app.focused() == "rows-item-f20", "Left must reach a parent");
    take(outline.app.dispatch(outline.at(Navigate{Direction::left, false}), CommandSource::keyboard));
    check(outline.scene.read().closed.contains("f20") && outline.app.focused() == "rows-item-f20" &&
              std::ranges::any_of(outline.shown(), [](const auto& row) { return row.first == "f20"; }),
          "Left again must collapse it in place");
    take(outline.app.update([&](Change& c) { c.set(outline.scene, Scene{outline.scene.read().folders, {}, {}, {}}); }));
    take(outline.app.update([](Change& c) {
        c.reveal_item("rows", "f30-4");
        c.focus("rows-item-f30-4");
    }));
    take(outline.app.update([&](Change& c) { c.scroll("rows", {0, outline.offset() + 60}); }));
    take(outline.app.update([&](Change& c) {
        auto next = outline.scene.read();
        next.closed = {"f28", "f29", "f30", "f31"};
        c.set(outline.scene, next);
    }));
    check(outline.app.focused() == "rows-item-f30" &&
              std::ranges::any_of(outline.shown(), [](const auto& row) { return row.first == "f30"; }),
          "Focus and the leading edge must go to the branch that hides them: " +
              outline.app.focused().value_or("none"));
}

// Focus that moved within view without a new composition still goes on to a row that was not realized for it.
// Every virtual collection requests more rows near an end that has them, once for each end, and keeps its place as they
// arrive.
void virtual_loading() {
    PlaceholderTextShaper text;
    struct Feed {
        Runtime app;
        Signal<std::vector<int>> rows;
        Signal<bool> before, after, on;
        std::string requests; // B or A for each.
        bool at_once = false;
        Feed(TextShaper& text, int kind, std::vector<int> first, bool more_before, bool more_after)
            : app({.viewport = {300, 300}, .text = &text}), rows(app.state("rows", std::move(first))),
              before(app.state("before", more_before)), after(app.state("after", more_after)),
              on(app.state("on", true)) {
            (void)take(app.command(Command("app.pick", "Pick").run([](Change&) {})));
            const auto load = take(app.command(Command("feed.load", "Load")
                                                   .parameter({.name = "older", .type = CommandParameterType::boolean})
                                                   .enabled(on)
                                                   .run([this](Change& c) {
                                                       const bool older = std::get<bool>(c.arguments().at("older"));
                                                       requests += older ? 'B' : 'A';
                                                       if (at_once) c.set(rows, grown(older));
                                                   })));
            take(app.mount([this, kind, load] {
                const VirtualLoading loading{before.read() ? std::optional(load.with({{"older", true}})) : std::nullopt,
                                             after.read() ? std::optional(load.with({{"older", false}}))
                                                          : std::nullopt};
                const VirtualRows near{.layout = app.virtual_layout("feed"), .estimate = 30, .loading = loading};
                const Props node{.id = "feed", .style = {.height = Dimension::points(120)}};
                std::vector<std::string> keys;
                for (const auto row : rows.read()) keys.push_back("r" + std::to_string(row));
                const auto each = [&]<class Row>(auto make) {
                    std::vector<Row> made;
                    for (const auto& key : keys) made.push_back(make(key));
                    return made;
                };
                const std::vector<TableColumn> columns{{"name", "Name"}};
                const auto made = [&]() -> Element {
                    if (kind == 0)
                        return ListView("Feed", std::nullopt, each.operator()<ListItem>([](const auto& key) {
                            return ListItem{.key = key, .label = key, .action = "app.pick"};
                        }),
                                        {.node = node, .virtual_rows = near});
                    if (kind == 1)
                        return TreeView("Feed", std::nullopt, each.operator()<TreeItem>([](const auto& key) {
                            return TreeItem{.key = key, .label = key, .action = "app.pick"};
                        }),
                                        {.node = node, .virtual_rows = near});
                    if (kind == 2)
                        return Table("Feed", columns,
                                     each.operator()<TableRow>([](const auto& key) { return TableRow{key, {key}}; }),
                                     {.node = node, .virtual_rows = near});
                    if (kind == 4)
                        return DataGrid("Feed", columns, each.operator()<DataGridRow>([](const auto& key) {
                            return DataGridRow{key, {DataGridCell{.text = key}}};
                        }),
                                        {.node = node, .virtual_rows = near});
                    if (kind == 5)
                        return TreeTable("Feed", std::nullopt, columns,
                                         each.operator()<TreeTableRow>([](const auto& key) {
                                             return TreeTableRow{.key = key,
                                                                 .cells = {DataGridCell{.text = key}},
                                                                 .action = "app.pick"};
                                         }),
                                         {.node = node, .virtual_rows = near});
                    return VirtualGrid(
                        "Feed", each.operator()<VirtualItem>([](const auto& key) { return VirtualItem{key, key}; }),
                        [&](std::size_t i) { return Text(keys[i]).height(Dimension::points(30)); },
                        {.node = node, .layout = app.virtual_layout("feed"), .estimate = 30, .loading = loading});
                }();
                return Column({made}).id("root");
            }));
        }
        std::vector<int> grown(bool older) const {
            auto next = rows.read();
            for (int i = 0; i < 20; ++i)
                if (older)
                    next.insert(next.begin(), next.empty() ? 0 : next.front() - 1);
                else
                    next.push_back(next.empty() ? 0 : next.back() + 1);
            return next;
        }
        void arrive(bool older) {
            take(app.update([&](Change& c) { c.set(rows, grown(older)); }));
        }
        void scroll(float to) {
            take(app.update([&](Change& c) { c.scroll("feed", {0, to}); }));
        }
        float offset() const { return app.scroll("feed")->geometry.offset.y; }
        float end() const { return app.scroll("feed")->geometry.extent.height - 120; }
    };
    std::vector<int> first;
    for (int i = 0; i < 20; ++i) first.push_back(i);
    for (int kind = 0; kind < 6; ++kind) {
        const auto named = [&](const char* what) { return std::string(what) + " in kind " + std::to_string(kind); };
        Feed feed(text, kind, first, false, true);
        check(feed.requests.empty(), named("An end that is far requests nothing"));
        feed.scroll(feed.end() - 100);
        check(feed.requests == "A", named("An end within a viewport requests more rows"));
        feed.scroll(feed.end());
        feed.scroll(0);
        feed.scroll(feed.end());
        check(feed.requests == "A", named("One end requests its rows once"));
        // A failed load is withdrawn and offered again.
        take(feed.app.update([&](Change& c) { c.set(feed.after, false); }));
        take(feed.app.update([&](Change& c) { c.set(feed.after, true); }));
        check(feed.requests == "AA", named("A command that returns is requested again"));
        const float at = feed.offset();
        feed.arrive(false);
        check(feed.offset() == at && feed.requests == "AA", named("Rows that arrive after the last keep the place"));

        // Rows before the first ones push what is shown nowhere.
        Feed past(text, kind, first, true, false);
        check(past.requests == "B", named("The first frame requests the rows before it"));
        const auto row = [&] {
            for (const auto& element : past.app.inspection().elements)
                if (element.id && element.id->ends_with("-r0") && element.geometry)
                    return element.geometry->border_box.origin.y;
            return -1.f;
        };
        const float shown = row();
        past.arrive(true);
        check(past.offset() > 400 && std::abs(row() - shown) < .1f && past.requests == "B",
              named("Rows that arrive before the first keep the place"));

        // An empty collection fills until an end is a viewport away, in the call that found it empty.
        Feed empty(text, kind, {}, true, true);
        check(empty.requests == "A", named("An empty collection requests its first rows"));
        empty.at_once = true;
        take(empty.app.update([&](Change& c) {
            c.set(empty.after, false);
            c.set(empty.before, false);
        }));
        const auto filled = take(empty.app.update([&](Change& c) { c.set(empty.after, true); }));
        check(empty.rows.read().size() == 20 && filled.executions.size() == 1 && empty.offset() == 0,
              named("Rows that arrive at once stop when there are enough"));

        // A command that is disabled fails nothing, and is requested again when the end is reached again.
        Feed off(text, kind, first, false, true);
        take(off.app.update([&](Change& c) { c.set(off.on, false); }));
        off.scroll(off.end());
        check(off.requests.empty() && off.offset() > 200, named("A disabled command does not stop the scroll"));
        take(off.app.update([&](Change& c) { c.set(off.on, true); }));
        off.scroll(0);
        off.scroll(off.end());
        check(off.requests == "A", named("A refused request is made again at the end"));
    }

    Runtime app({.viewport = {300, 300}, .text = &text});
    const auto load = take(app.command(Command("feed.load", "Load").run([](Change&) {})));
    const auto refused = app.mount([&] {
        return ListView("Feed", std::nullopt, std::vector<ListItem>{},
                        {.node = {.id = "feed", .style = {.height = Dimension::points(120)}},
                         .virtual_rows = VirtualRows{
                             .layout = app.virtual_layout("feed"), .follow_end = true, .loading = {{}, load}}});
    });
    check(!refused && refused.diagnostics.front().code == "virtual_load", "A followed end must not load rows");
}

void virtual_rows_far_apart() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {300, 300}, .text = &text});
    take(app.command(Command("app.pick", "Pick").run([](Change&) {})));
    take(app.mount([&] {
        std::vector<ListItem> rows;
        for (int i = 0; i < 200; ++i)
            rows.push_back({"r" + std::to_string(i), std::to_string(i), "app.pick", i > 3 && i < 90});
        return Column({ListView("Rows", {}, rows,
                                {.node = {.id = "rows", .style = {.height = Dimension::points(200)}},
                                 .virtual_rows = VirtualRows{app.virtual_layout("rows")}})})
            .id("root");
    }));
    std::int64_t tick = 0;
    const auto send = [&](decltype(InputEvent::data) data) {
        take(app.dispatch({std::chrono::microseconds{++tick}, std::move(data)}, CommandSource::keyboard));
    };
    send(FocusNext{});
    for (int i = 0; i < 3; ++i) send(Navigate{Direction::down, false});
    check(app.focused() == "rows-item-r3", "Focus must reach the last enabled row in view");
    send(Navigate{Direction::down, false});
    check(app.focused() == "rows-item-r90" && app.scroll("rows")->geometry.offset.y > 500,
          "Down must reach and reveal the next enabled row: " + app.focused().value_or("none"));
}

// A Table, DataGrid or TreeTable with virtual rows shows, stripes and focuses what one that realizes every row does.
void virtual_tables() {
    PlaceholderTextShaper text;
    enum class Kind { table, selectable, grid, tree };
    struct Sheet {
        Runtime app;
        Signal<std::string> chosen;
        Signal<std::set<int>> gone;
        std::int64_t tick = 0;
        Sheet(TextShaper& text, Kind kind, bool every)
            : app({.viewport = {300, 300}, .text = &text}), chosen(app.state("chosen", std::string())),
              gone(app.state("gone", std::set<int>{})) {
            take(app.command(Command("app.pick", "Pick").run([](Change&) {})));
            take(app.mount([this, kind, every] {
                const std::vector<TableColumn> columns{{"name", "Name"}, {"note", "Note", GridTrack::points(90)}};
                TableProps props{
                    .node = {.id = "rows", .style = {.height = Dimension::points(200), .padding = Edges{6, 0, 8, 0}}},
                    .striped = true};
                if (!every) props.virtual_rows = VirtualRows{app.virtual_layout("rows"), 31};
                std::vector<TableRow> plain;
                std::vector<DataGridRow> cells;
                std::vector<TreeTableRow> tree;
                for (int i = 0; i < 160; ++i) {
                    if (gone.read().contains(i)) continue;
                    const auto key = "r" + std::to_string(i);
                    // Some notes wrap, which makes their rows taller.
                    const std::string note = i % 4 == 1 ? "a note that takes some lines" : "note";
                    plain.push_back({key, {key, note}});
                    cells.push_back({key, {{key, i % 3 ? "app.pick" : ""}, {note}}});
                    TreeTableRow row{.key = key, .cells = {{key}, {note}}, .action = "app.pick"};
                    if (i % 8 == 0) {
                        row.toggle_action = "app.pick";
                        row.expanded = i % 24 != 16;
                        row.children.push_back({.key = key + "-in", .cells = {{"in"}, {note}}, .action = "app.pick"});
                    }
                    tree.push_back(std::move(row));
                }
                auto made = kind == Kind::table        ? Table("Rows", columns, plain, props)
                            : kind == Kind::selectable ? Table("Rows", bind(chosen), columns, plain, props)
                            : kind == Kind::grid
                                ? DataGrid("Rows", columns, cells, props)
                                : TreeTable("Rows", std::nullopt, columns, tree,
                                            {.node = props.node, .striped = true, .virtual_rows = props.virtual_rows});
                return Column({std::move(made)}).id("root");
            }));
        }
        void scroll(float to) {
            take(app.update([&](Change& c) { c.scroll("rows", {0, to}); }));
        }
        void send(decltype(InputEvent::data) data) {
            take(app.dispatch({std::chrono::microseconds{++tick}, std::move(data)}, CommandSource::keyboard));
        }
        // The displayed elements in view and where each stands.
        std::vector<std::pair<std::string, float>> shown() const {
            std::vector<std::pair<std::string, float>> result;
            for (const auto& element : app.inspection().elements)
                if (element.id && element.geometry)
                    if (const auto& box = element.geometry->border_box;
                        box.origin.y + box.size.height > 1 && box.origin.y < 199)
                        result.emplace_back(*element.id, std::round(box.origin.y * 10) / 10);
            return result;
        }
    };
    const auto pixels = [](const Runtime& app) {
        auto list = app.frame(); // Placeholder glyphs have no atlas.
        std::erase_if(list.commands,
                      [](const DrawCommand& command) { return std::holds_alternative<DrawGlyphRun>(command); });
        std::vector<std::uint8_t> target(300 * 300 * 4);
        CpuRenderer renderer;
        renderer.set_target({{300, 300}, target});
        check(renderer.submit({1, {300, 300}, 1}, list).empty(), "The frame submits");
        return target;
    };
    for (const auto kind : {Kind::table, Kind::selectable, Kind::grid, Kind::tree}) {
        const auto name = std::array{"A Table", "A selectable Table", "A DataGrid", "A TreeTable"}.at(
                              static_cast<std::size_t>(kind)) +
                          std::string(" with virtual rows");
        Sheet some(text, kind, false), every(text, kind, true);
        check(some.app.inspection().elements.size() * 3 < every.app.inspection().elements.size(),
              name + " must realize only some rows");
        const auto alike = [&](const std::string& when) {
            check(some.shown() == every.shown() && some.app.focused() == every.app.focused() &&
                      pixels(some.app) == pixels(every.app),
                  name + " must show, paint and focus what one of every row does " + when + ": " +
                      some.app.focused().value_or("none") + " and " + every.app.focused().value_or("none"));
        };
        alike("at first");
        const auto end = [](const Sheet& sheet) { return sheet.app.scroll("rows")->geometry.extent.height; };
        for (float y = 0; y < end(every); y += 150) some.scroll(y);
        check(end(some) == end(every), name + " must be as tall as every row stacked once they are measured");
        for (const float y : {0.f, 20.f, 1234.f, 1e5f}) {
            some.scroll(y);
            every.scroll(y);
            alike("at " + std::to_string(y));
        }
        const auto facts = take(some.app.semantic("rows"));
        const auto rows = kind == Kind::tree ? 174u : 160u;
        const std::string item = kind == Kind::table || kind == Kind::grid ? "rows-row-" : "rows-item-";
        check(facts.item_count == rows && take(some.app.semantic(item + "r159")).item_position == rows,
              name + " must say how many rows it has: " + std::to_string(facts.item_count.value_or(0)));
        check(!take(every.app.semantic("rows")).item_count, "A table of every row must report no count");
        if (kind == Kind::table) continue; // Nothing in it takes focus.
        for (auto* sheet : {&some, &every}) {
            const auto first = kind == Kind::grid ? table_cell_id("rows", "r1", "name") : item + "r1";
            take(sheet->app.update([&](Change& c) {
                c.scroll("rows", {0, 0});
                c.focus(first);
            }));
        }
        for (int i = 0; i < 25; ++i) {
            for (auto* sheet : {&some, &every}) sheet->send(Navigate{Direction::down, false});
            alike("after Down " + std::to_string(i));
        }
        for (auto* sheet : {&some, &every}) sheet->scroll(3000);
        alike("scrolled from the focused row");
        for (auto* sheet : {&some, &every}) sheet->send(FocusNext{});
        alike("after Tab from out of view");
        if (kind != Kind::grid) {
            for (auto* sheet : {&some, &every}) sheet->send(KeyDown{Key::end});
            alike("after End");
            check(some.app.focused() == "rows-item-r159", "End must reach the last row");
        }
        if (kind == Kind::selectable) {
            for (auto* sheet : {&some, &every}) sheet->send(Activate{});
            alike("selected");
            check(some.chosen.read() == "r159", "A virtual row must select");
        }
        // Rows that leave above the ones in view do not move them.
        some.scroll(2000);
        const auto before = some.shown();
        take(some.app.update([&](Change& c) { c.set(some.gone, std::set<int>{1, 2, 3, 4}); }));
        check(some.shown() == before, name + " must keep its rows in view in place");
    }
    // A table that no document could hold.
    std::vector<TableRow> many;
    for (int i = 0; i < 20000; ++i) many.push_back({std::to_string(i), {std::to_string(i)}});
    Runtime app({.viewport = {300, 300}, .text = &text});
    take(app.mount([&] {
        return Column({Table("Many", {{"name", "Name"}}, many,
                             {.node = {.id = "many", .style = {.height = Dimension::points(200)}},
                              .virtual_rows = VirtualRows{app.virtual_layout("many"), 31}})})
            .id("root");
    }));
    take(app.update([](Change& c) { c.reveal_item("many", "15000"); }));
    check(take(app.semantic("many-row-15000")).item_position == 15001 && app.inspection().elements.size() < 120,
          "A change must reach any row of a large table");
}

// Rows that arrows, focus and changes bring into view stop below a header row that holds the top edge.
void virtual_rows_under_a_sticky_header() {
    PlaceholderTextShaper text;
    for (const bool every : {true, false}) {
        const std::string name = every ? "A table of every row" : "A table with virtual rows";
        StyleSheet sheet;
        sheet.rules = {{StyleSelector::of_class("Held::header_row"),
                        {.background = Color{1, 1, 1, 1}, .position = Position::sticky, .top = 0.f, .z_index = 1}}};
        Runtime app({.viewport = {300, 300}, .text = &text, .sheet = &sheet});
        const auto chosen = app.state("chosen", std::string());
        take(app.mount([&] {
            std::vector<TableRow> rows;
            for (int i = 0; i < 160; ++i) rows.push_back({"r" + std::to_string(i), {std::to_string(i)}});
            TableProps props{.node = {.id = "rows", .classes = {"Held"}, .style = {.height = Dimension::points(200)}}};
            if (!every) props.virtual_rows = VirtualRows{app.virtual_layout("rows"), 31};
            return Column({Table("Rows", bind(chosen), {{"name", "Name"}}, rows, props)}).id("root");
        }));
        const auto box = [&](const std::string& id) {
            for (const auto& element : app.inspection().elements)
                if (element.id == id && element.geometry) return element.geometry->border_box;
            throw std::runtime_error(id + " is not displayed");
        };
        const auto below = [&](const std::string& id, const std::string& when) {
            const auto header = box("rows-header");
            const float edge = header.origin.y + header.size.height;
            check(header.origin.y == 0 && std::abs(box(id).origin.y - edge) < .1f,
                  name + " must bring a row to the header's edge " + when + ": " + std::to_string(box(id).origin.y));
        };
        take(app.update([](Change& c) { c.focus("rows-item-r1"); }));
        std::int64_t tick = 0;
        const auto send = [&](decltype(InputEvent::data) data) {
            take(app.dispatch({std::chrono::microseconds{++tick}, std::move(data)}, CommandSource::keyboard));
        };
        for (int i = 0; i < 39; ++i) send(Navigate{Direction::down, false});
        for (int i = 0; i < 20; ++i) send(Navigate{Direction::up, false});
        check(app.focused() == "rows-item-r20", "Arrows must move by rows");
        below("rows-item-r20", "that arrows reach upward");
        if (every) continue;
        take(app.update([](Change& c) { c.scroll("rows", {0, 4000}); }));
        take(app.update([](Change& c) { c.reveal_item("rows", "r60"); }));
        below("rows-item-r60", "that a change reveals");
    }
}

// Keys move focus between rows wider than the table's viewport without scrolling sideways, whichever box scrolls.
void rows_wider_than_the_viewport() {
    PlaceholderTextShaper text;
    for (const bool nested : {false, true}) {
        const std::string name = nested ? "A tree table in a ScrollView" : "A tree table that scrolls by itself";
        Runtime app({.viewport = {300, 100}, .text = &text});
        const auto chosen = app.state("chosen", std::string());
        take(app.mount([&] {
            std::vector<TreeTableRow> rows;
            for (int i = 0; i < 20; ++i)
                rows.push_back({.key = "r" + std::to_string(i), .cells = {{std::to_string(i)}, {"Mesh"}}});
            auto table = TreeTable("Prims", bind(chosen),
                                   {{"name", "Name", GridTrack::points(400)}, {"type", "Type", GridTrack::points(200)}},
                                   rows, {.node = {.id = "prims", .style = {.min_width = nested ? 600.f : 0.f}}});
            const Dimension height = Dimension::points(100);
            return nested ? ScrollView({table}, {.id = "outer", .style = {.height = height}}) : table.height(height);
        }));
        const auto offset = [&] { return app.scroll(nested ? "outer" : "prims")->geometry.offset; };
        std::int64_t tick = 0;
        const auto send = [&](decltype(InputEvent::data) data) {
            take(app.dispatch({std::chrono::microseconds{++tick}, std::move(data)}, CommandSource::keyboard));
        };
        send(Scroll{{150, 50}, {120, 0}});
        send(PointerDown{{1}, {150, 45}, PointerButton::primary, {}});
        send(PointerUp{{1}, {150, 45}, PointerButton::primary, {}});
        check(app.focused() == "prims-item-r0" && offset() == Point{120, 0}, name + " must keep its place at a press");
        for (int i = 0; i < 6; ++i) send(Navigate{Direction::down, false});
        check(app.focused() == "prims-item-r6" && offset().x == 120 && offset().y > 0,
              name + " must scroll down to the focused row and not sideways");
        for (int i = 0; i < 6; ++i) send(Navigate{Direction::up, false});
        check(app.focused() == "prims-item-r0" && offset().x == 120 && offset().y <= 31,
              name + " must scroll up to the focused row and not sideways");
    }
}

// The handles of one table are one Tab stop, Control with an arrow moves between them, and a dialog starts at what it
// would without them.
void handle_focus() {
    PlaceholderTextShaper text;
    for (const bool only : {false, true}) {
        Runtime app({.viewport = {600, 400}, .text = &text});
        const auto open = app.state("open", false);
        const auto widths = app.state("widths", ColumnWidths{});
        take(app.command(Command("app.press", "Press").run([](Change&) {})));
        take(app.command(Command("app.close", "Close").run([=](Change& change) { change.set(open, false); })));
        take(app.mount([=] {
            std::vector<TreeTableRow> rows;
            if (!only)
                for (const auto* key : {"a", "b"})
                    rows.push_back({.key = key, .cells = {{key}, {"On"}, {"1"}}, .action = "app.press"});
            std::vector<Element> parts{Button("Open", "app.press").id("opener")};
            if (open.read())
                parts.push_back(Dialog("Flags",
                                       {TreeTable("Flags", std::optional<std::string>{},
                                                  {{"name", "Name"}, {"state", "State"}, {"count", "Count"}}, rows,
                                                  {.node = {.id = "rows"}, .widths = bind(widths)})},
                                       {.node = {.id = "dialog"}, .open = true, .close = "app.close"}));
            return Column(std::move(parts), {.id = "root"});
        }));
        std::int64_t tick = 0;
        const auto send = [&](decltype(InputEvent::data) data) {
            const auto update =
                take(app.dispatch({std::chrono::microseconds{++tick}, std::move(data)}, CommandSource::keyboard));
            return std::pair{app.focused().value_or("-"), update.consumed};
        };
        using Seen = std::pair<std::string, bool>;
        const KeyDown right{Key::right, {.control = true}}, left{Key::left, {.control = true}};
        take(app.update([&](Change& change) { change.set(open, true); }));
        if (only) {
            check(app.focused() == "rows-resize-name", "A dialog with nothing else must focus a handle");
            continue;
        }
        check(app.focused() == "rows-item-a", "A dialog must start at the first row, not at a column's handle");
        check(send(FocusPrevious{}).first == "rows-resize-name", "Shift+Tab must go from the first row to one handle");
        take(app.update([](Change& change) { change.focus("rows-item-b"); }));
        check(send(FocusNext{}).first == "rows-resize-name", "Tab must enter the handles at the first one");
        check(send(right) == Seen{"rows-resize-state", true} && send(right) == Seen{"rows-resize-count", true} &&
                  send(right) == Seen{"rows-resize-count", true} && send(left) == Seen{"rows-resize-state", true} &&
                  widths.read() == ColumnWidths{},
              "Control with an arrow must move between the handles and stay at the last");
        check(send(FocusNext{}).first == "rows-item-a", "Tab must leave all handles for the rows");
        check(send(FocusPrevious{}).first == "rows-resize-name", "Shift+Tab must enter the handles once");
        check(!send(KeyDown{Key::left, {.shift = true, .control = true}}).second,
              "Other modifiers must stay the host's");
        (void)send(right);
        (void)send(KeyDown{Key::right});
        check(widths.read().points.contains("state"), "A handle reached by key must resize its column");
        (void)send(Cancel{});
        take(app.update([](Change& change) { change.focus("opener"); }));
    }
}

// A person drags the border at the right of a header, or moves it by key, and the state the table binds holds the width:
// in every kind of table, with every row or virtual ones, while the other columns share what is left.
enum class Resized { table, selectable, grid, tree, tree_bound };
void column_resizing() {
    PlaceholderTextShaper text;
    for (const auto kind : {Resized::table, Resized::selectable, Resized::grid, Resized::tree, Resized::tree_bound})
        for (const bool near : {false, true}) {
            const auto name = "Table kind " + std::to_string(int(kind)) + (near ? " with virtual rows" : "");
            StyleSheet sheet;
            sheet.rules = {{StyleSelector::of_class("Held::header_row"),
                            {.background = Color{1, 1, 1, 1}, .position = Position::sticky, .top = 0.f, .z_index = 1}}};
            Runtime app({.viewport = {400, 200}, .text = &text, .sheet = &sheet});
            const auto widths = app.state("widths", ColumnWidths{});
            const auto chosen = app.state("chosen", std::string());
            int pressed = 0;
            take(app.command(Command("app.press", "Press").run([&](Change&) { ++pressed; })));
            take(app.mount([&] {
                const std::vector<TableColumn> columns{{"name", "Name", GridTrack::fraction(3)},
                                                       {.key = "type", .label = "Type", .width = GridTrack::points(80)},
                                                       {.key = "mode", .label = "Mode", .min_width = 40}};
                const Props node{.id = "t", .classes = {"Held"}, .style = {.height = Dimension::points(150)}};
                TableProps props{.node = node, .widths = bind(widths)};
                TreeTableProps tree{.node = node, .widths = bind(widths)};
                if (near) props.virtual_rows = tree.virtual_rows = VirtualRows{app.virtual_layout("t")};
                std::vector<TableRow> rows;
                std::vector<DataGridRow> cells;
                std::vector<TreeTableRow> items;
                for (int i = 0; i < 30; ++i) {
                    const auto key = "r" + std::to_string(i);
                    rows.push_back({key, {key, "Mesh", "Full"}});
                    cells.push_back({key, {{key}, {"Mesh", "app.press"}, {"Full"}}});
                    items.push_back({.key = key,
                                     .cells = {{key}, {"Mesh", "app.press"}, {"Full"}},
                                     .action = kind == Resized::tree ? "app.press" : ""});
                }
                auto table = kind == Resized::table        ? Table("T", columns, rows, props)
                             : kind == Resized::selectable ? Table("T", bind(chosen), columns, rows, props)
                             : kind == Resized::grid       ? DataGrid("T", columns, cells, props)
                             : kind == Resized::tree
                                 ? TreeTable("T", std::optional<std::string>(), columns, items, tree)
                                 : TreeTable("T", bind(chosen), columns, items, tree);
                return Column({std::move(table)}).id("root");
            }));
            const auto box = [&](const std::string& id) {
                for (const auto& element : app.inspection().elements)
                    if (element.id == id && element.geometry) return element.geometry->border_box;
                throw std::runtime_error(name + ": " + id + " is not displayed");
            };
            const auto width = [&](const std::string& column) { return box("t-column-" + column).size.width; };
            const auto shared = [&](const std::string& when) {
                for (const auto* row : {"r0", "r1"})
                    for (const auto* column : {"name", "type", "mode"}) {
                        const auto cell = box(table_cell_id("t", row, column)),
                                   header = box("t-column-" + std::string(column));
                        check(cell.origin.x == header.origin.x && cell.size.width == header.size.width,
                              name + " must keep its cells under their headers " + when);
                    }
            };
            std::int64_t tick = 0;
            const auto send = [&](decltype(InputEvent::data) data) {
                return take(app.dispatch({std::chrono::microseconds{++tick}, std::move(data)}, CommandSource::pointer));
            };
            check(width("name") == 240 && width("type") == 80 && width("mode") == 80 && widths.read() == ColumnWidths{},
                  name + " must have its declared widths until a person changes them");
            const auto type = box("t-resize-type");
            check(type.size.width == 8 && type.origin.x + 8 == box("t-column-type").origin.x + 80 &&
                      type.size.height >= 30 && app.press_target({type.origin.x + 1, 10}) == "t-resize-type",
                  name + " must take a press beside the line at a header's right");

            // Beside the line, past the least width and back; the others share what is left and fill the table.
            const Point grip{type.origin.x + 1, 10};
            send(PointerDown{{1}, grip, PointerButton::primary, {}});
            check(app.captured() == "t-resize-type" && app.focused() == "t-resize-type" && widths.read().points.empty(),
                  name + " must hold the handle a press takes without moving it");
            check(send(PointerMove{{1}, {grip.x + 40, 100}}).consumed && widths.read().points.at("type") == 120 &&
                      width("type") == 120 && width("name") == 210 && width("mode") == 70,
                  name + " must follow the pointer, also over its rows");
            shared("during a drag");
            send(PointerMove{{1}, {grip.x - 300, 100}});
            check(width("type") == 24 && widths.read().points.at("type") == 24, name + " must keep a least width");
            send(PointerUp{{1}, {grip.x + 20, 100}, PointerButton::primary, {}});
            check(width("type") == 100 && !app.captured() && pressed == 0 && chosen.read().empty() &&
                      app.focused() == "t-resize-type",
                  name + " must end the drag where the pointer lets go, without a row or cell taking the press");
            send(PointerMove{{1}, {grip.x + 90, 100}});
            check(width("type") == 100, name + " must not follow the pointer after its release");

            // A cancelled drag keeps what was accepted last, and Escape ends one too.
            const auto wide = box("t-resize-name");
            send(PointerDown{{1}, {wide.origin.x + 4, 10}, PointerButton::primary, {}});
            send(PointerMove{{1}, {wide.origin.x - 6, 10}});
            send(KeyDown{Key::escape});
            send(PointerMove{{1}, {wide.origin.x - 60, 10}});
            const auto held = widths.read().points.at("name");
            check(!app.captured() && std::abs(held - 215) < .01f && std::abs(width("mode") - 85) < .01f,
                  name + " must give an fr column the width it had, less the drag, and leave the drag at Escape");

            // By key, on the focused handle.
            take(app.update([](Change& c) { c.focus("t-resize-mode"); }));
            const float mode = width("mode");
            send(KeyDown{Key::right});
            check(std::abs(width("mode") - mode - 8) < .01f, name + " must widen a column by a step");
            send(Navigate{Direction::left, false});
            check(std::abs(width("mode") - mode) < .01f, name + " must narrow a column by a step");
            send(KeyDown{Key::home});
            check(width("mode") == 40 && width("name") == held, name + " must narrow a column to its least width");
            send(KeyDown{Key::end});
            check(width("mode") == 40, name + " has no widest width to go to");
            shared("after keys");

            // The state restores widths, within what the table takes, and gives the fr shares back.
            take(app.update([&](Change& change) {
                change.set(widths, ColumnWidths{{{"name", 600.f}, {"type", 3.f}, {"gone", 5.f}}});
                change.scroll("t", {});
            }));
            check(width("name") == 600 && width("type") == 24 && width("mode") == 40 &&
                      app.scroll("t")->geometry.extent.width == 664 && box("t-header").size.width == 664,
                  name + " must scroll sideways rather than squeeze an fr column below its least width");
            const float past = box("t-resize-type").origin.x + 4;
            take(app.update([&](Change& change) { change.scroll("t", {250, 60}); }));
            check(app.press_target({past - 250, 10}) == "t-resize-type",
                  name + " must have handles in its sticky header");
            send(PointerDown{{1}, {past - 250, 10}, PointerButton::primary, {}});
            send(PointerUp{{1}, {past - 240, 10}, PointerButton::primary, {}});
            check(width("type") == 34 && app.scroll("t")->geometry.offset == Point{250, 60},
                  name + " must resize where it is scrolled to");
            take(app.update([&](Change& change) { change.set(widths, ColumnWidths{}); }));
            check(width("name") == 240 && width("type") == 80 && width("mode") == 80,
                  name + " must take its declared widths back");

            // What an agent and assistive technology see: a control beside the header's name, whose command takes a width.
            const auto handle = take(app.semantic("t-resize-type"));
            check(handle.role == SemanticRole::separator && handle.name == "Resize Type: 80 logical units" &&
                      handle.focusable && handle.actions == std::vector<SemanticAction>{{"activate", "state.widths"}} &&
                      take(app.semantic("t-resize-name")).name == "Resize Name" &&
                      take(app.semantic("t-column-type")).name == "Type" &&
                      take(app.semantic(table_cell_id("t", "r1", "type"))).name == "Type",
                  name + " must name its handles apart from its headers and cells");
            take(app.invoke("state.widths", {{"key", CommandValue("type")}, {"width", CommandValue(90.)}}));
            check(width("type") == 90, name + " must take a width from a command");
        }

    handle_focus();

    // A column near the far end of a table with virtual columns resizes as any other and stays while it is dragged.
    Runtime app({.viewport = {300, 160}, .text = &text});
    const auto widths = app.state("widths", ColumnWidths{{{"c3", 80.f}}});
    take(app.mount([&] {
        std::vector<TableColumn> columns;
        TableRow row{"row", {}};
        for (int i = 0; i < 200; ++i) {
            columns.push_back({"c" + std::to_string(i), "C" + std::to_string(i), GridTrack::points(50)});
            row.cells.push_back(std::to_string(i));
        }
        return Column({Table("Wide", columns, {row},
                             {.node = {.id = "wide", .style = {.height = Dimension::points(120)}},
                              .virtual_rows = VirtualRows{app.virtual_layout("wide")},
                              .virtual_columns = true,
                              .widths = bind(widths)})})
            .id("root");
    }));
    take(app.update([](Change& change) { change.reveal_column("wide", "c150"); }));
    const auto before = take(app.semantic("wide-resize-c150"));
    const auto at = center(app, "wide-resize-c150");
    take(app.dispatch({1us, PointerDown{{1}, at}}, CommandSource::pointer));
    take(app.dispatch({2us, PointerMove{{1}, {at.x + 25, at.y}}}, CommandSource::pointer));
    take(app.dispatch({3us, PointerUp{{1}, {at.x + 25, at.y}}}, CommandSource::pointer));
    check(before.name == "Resize C150: 50 logical units" && widths.read().points.at("c150") == 75 &&
              app.scroll("wide")->geometry.extent.width == 200 * 50 + 30 + 25,
          "A virtual column must resize where it is realized");
    // Focus goes on from handle to handle past what is realized, and brings each into view.
    for (int i = 151; i < 190; ++i) {
        const auto id = "wide-resize-c" + std::to_string(i);
        take(app.dispatch({std::chrono::microseconds(i), KeyDown{Key::right, {.control = true}}},
                          CommandSource::keyboard));
        const auto place = center(app, id);
        check(app.focused() == id && place.x > 0 && place.x < 300, "Focus must reach the handle " + id);
    }

    Session session;
    check(std::ranges::count(
              session.lower(Table("T", {{.key = "a", .label = "A", .min_width = -1}}, {}, {.node = {.id = "t"}}))
                  .diagnostics,
              "table_column_min_width", &Diagnostic::code) == 1,
          "A negative least width must be refused");
}

// A table with virtual columns shows and focuses what one that realizes every column does, however it is scrolled.
enum class ColumnKind { table, selectable, grid, tree };
void virtual_columns(ColumnKind kind) {
    using Kind = ColumnKind;
    PlaceholderTextShaper text;
    constexpr int column_count = 40, row_count = 50;
    struct Sheet {
        Runtime app;
        Signal<std::string> chosen;
        Signal<int> version;
        std::int64_t tick = 0;
        Sheet(TextShaper& text, Kind kind, bool every)
            : app({.viewport = {300, 300}, .text = &text}), chosen(app.state("chosen", std::string())),
              version(app.state("version", 0)) {
            take(app.command(Command("app.pick", "Pick").run([](Change&) {})));
            take(app.mount([this, kind, every] {
                std::vector<TableColumn> columns;
                // Version 1 takes three columns out near the start.
                const auto there = [&](int c) { return !version.read() || c < 2 || c > 4; };
                for (int c = 0; c < column_count; ++c)
                    if (there(c))
                        columns.push_back({"c" + std::to_string(c), "Column " + std::to_string(c),
                                           GridTrack::points(60 + static_cast<float>(c % 5) * 11)});
                std::vector<TableRow> plain;
                std::vector<DataGridRow> cells;
                std::vector<TreeTableRow> tree;
                for (int r = 0; r < row_count; ++r) {
                    const auto key = "r" + std::to_string(r);
                    TableRow row{key, {}};
                    DataGridRow grid{key, {}};
                    for (int c = 0; c < column_count; ++c) {
                        if (!there(c)) continue;
                        const auto value = std::to_string(r) + "." + std::to_string(c);
                        row.cells.push_back(value);
                        // Cells that take focus are far apart in some rows, and one row has none.
                        const bool focusable = r != 7 && (r % 3 == 0 ? c % 13 == 1 : c % 4 == 1);
                        grid.cells.push_back({value, focusable ? "app.pick" : ""});
                    }
                    plain.push_back(std::move(row));
                    TreeTableRow item{.key = key, .cells = grid.cells, .action = "app.pick"};
                    if (r % 10 == 0) {
                        item.toggle_action = "app.pick";
                        item.expanded = r % 20 == 0;
                        item.children.push_back({.key = key + "-in", .cells = grid.cells, .action = "app.pick"});
                    }
                    cells.push_back(std::move(grid));
                    tree.push_back(std::move(item));
                }
                TableProps props{
                    .node = {.id = "rows", .style = {.height = Dimension::points(200), .padding = Edges{0, 9, 0, 6}}},
                    .striped = true,
                    .virtual_rows = VirtualRows{app.virtual_layout("rows"), 31},
                    .virtual_columns = !every};
                auto made = kind == Kind::table        ? Table("Rows", columns, plain, props)
                            : kind == Kind::selectable ? Table("Rows", bind(chosen), columns, plain, props)
                            : kind == Kind::grid       ? DataGrid("Rows", columns, cells, props)
                                                       : TreeTable("Rows", std::nullopt, columns, tree,
                                                                   {.node = props.node,
                                                                    .striped = true,
                                                                    .virtual_rows = props.virtual_rows,
                                                                    .virtual_columns = props.virtual_columns});
                return Column({std::move(made), Button("After", "app.pick").id("after")}).id("root");
            }));
        }
        void scroll(Point to) {
            take(app.update([&](Change& c) { c.scroll("rows", to); }));
        }
        void send(decltype(InputEvent::data) data) {
            take(app.dispatch({std::chrono::microseconds{++tick}, std::move(data)}, CommandSource::keyboard));
        }
        // The displayed elements in view and where each stands.
        std::vector<std::pair<std::string, Rect>> shown() const {
            std::vector<std::pair<std::string, Rect>> result;
            for (const auto& element : app.inspection().elements)
                if (element.id && element.geometry)
                    if (auto box = element.geometry->border_box;
                        box.origin.y + box.size.height > 1 && box.origin.y < 199 && box.origin.x + box.size.width > 1 &&
                        box.origin.x < 299) {
                        for (auto* value : {&box.origin.x, &box.origin.y, &box.size.width, &box.size.height})
                            *value = std::round(*value * 10) / 10;
                        result.emplace_back(*element.id, box);
                    }
            return result;
        }
    };
    const auto pixels = [](const Runtime& app) {
        auto list = app.frame(); // Placeholder glyphs have no atlas.
        std::erase_if(list.commands,
                      [](const DrawCommand& command) { return std::holds_alternative<DrawGlyphRun>(command); });
        std::vector<std::uint8_t> target(300 * 300 * 4);
        CpuRenderer renderer;
        renderer.set_target({{300, 300}, target});
        check(renderer.submit({1, {300, 300}, 1}, list).empty(), "The frame submits");
        return target;
    };
    const auto name =
        std::array{"A Table", "A selectable Table", "A DataGrid", "A TreeTable"}.at(static_cast<std::size_t>(kind)) +
        std::string(" with virtual columns");
    Sheet some(text, kind, false), every(text, kind, true);
    const auto alike = [&](const std::string& when) {
        const auto a = some.shown(), b = every.shown();
        const auto differ = std::ranges::mismatch(a, b);
        check(a == b && some.app.focused() == every.app.focused() && pixels(some.app) == pixels(every.app),
              name + " must show, paint and focus what one of every column does " + when + ": " +
                  some.app.focused().value_or("none") + " and " + every.app.focused().value_or("none") + ", " +
                  (differ.in1 == a.end() ? "end" : differ.in1->first) + " and " +
                  (differ.in2 == b.end() ? "end" : differ.in2->first));
    };
    const auto both = [&](const auto& change, const std::string& when) {
        for (auto* sheet : {&some, &every}) change(*sheet);
        alike(when);
    };
    alike("at first");
    check(some.app.inspection().elements.size() * 2 < every.app.inspection().elements.size(),
          name + " must realize only some columns");
    check(some.app.scroll("rows")->geometry.extent == every.app.scroll("rows")->geometry.extent,
          name + " must scroll as far as one of every column");
    for (const Point to : {Point{200, 0}, Point{1234, 300}, Point{1e5f, 1e5f}, Point{777, 31}, Point{0, 0}})
        both([&](Sheet& sheet) { sheet.scroll(to); }, "scrolled to " + std::to_string(to.x));
    const auto header = take(some.app.semantic("rows-header"));
    check(header.item_count == 40u && take(some.app.semantic("rows-column-c1")).item_position == 2u,
          name + " must say how many columns it has and which one each is");
    both([&](Sheet& sheet) { sheet.scroll({900, 0}); }, "scrolled for a resize");
    both([&](Sheet& sheet) { take(sheet.app.resize({180, 300})); }, "in a narrower viewport");
    both([&](Sheet& sheet) { take(sheet.app.resize({300, 300})); }, "in a wider viewport");
    take(some.app.update([](Change& c) {
        c.reveal_column("rows", "c30");
        c.reveal_item("rows", "r40");
    }));
    const auto view = some.shown();
    const auto cell =
        std::ranges::find(view, table_cell_id("rows", "r40", "c30"), &std::pair<std::string, Rect>::first);
    const auto offset = some.app.scroll("rows")->geometry.offset;
    check(cell != view.end() && cell->second.origin.x >= 0 && cell->second.origin.x + cell->second.size.width <= 300 &&
              offset.x > 900,
          name + " must bring a cell of any column into view");
    both([&](Sheet& sheet) { sheet.scroll(offset); }, "with a cell revealed");
    const auto refused = some.app.update([](Change& c) { c.reveal_column("rows", "none"); });
    check(!refused && refused.diagnostics.front().code == "runtime_virtual_target",
          "A column that does not exist must be refused");
    if (kind != Kind::table) {
        const auto from = kind == Kind::grid ? table_cell_id("rows", "r1", "c5") : std::string("rows-item-r1");
        both(
            [&](Sheet& sheet) {
                take(sheet.app.update([&](Change& c) { c.scroll("rows", {0, 0}); }));
                take(sheet.app.update([&](Change& c) { c.focus(from); }));
            },
            "with focus");
        const auto keys = [&](auto data, int times, const std::string& what) {
            for (int i = 0; i < times; ++i)
                both([&](Sheet& sheet) { sheet.send(data); }, "after " + what + " " + std::to_string(i));
        };
        if (kind == Kind::grid) {
            keys(Navigate{Direction::right, false}, 12, "Right");
            keys(Navigate{Direction::down, false}, 6, "Down");
            keys(Navigate{Direction::left, false}, 12, "Left");
        }
        keys(FocusNext{}, 30, "Tab");
        keys(FocusPrevious{}, 34, "Shift+Tab");
        both([&](Sheet& sheet) { sheet.scroll({1500, 900}); }, "scrolled away from the focused cell");
        keys(FocusNext{}, 3, "Tab from out of view");
        both([&](Sheet& sheet) { take(sheet.app.update([](Change& c) { c.focus("after"); })); },
             "with focus after the table");
        keys(FocusPrevious{}, 2, "Shift+Tab into the table");
    }
    both(
        [&](Sheet& sheet) {
            sheet.scroll({700, 0});
            take(sheet.app.update([&](Change& c) { c.set(sheet.version, 1); }));
        },
        "after columns leave");
}

// Limits of virtual columns that hold for any kind of table.
void virtual_column_limits() {
    PlaceholderTextShaper text;
    // More columns than a grid has tracks.
    std::vector<TableColumn> wide;
    TableRow row{"row", {}};
    for (int c = 0; c < 3000; ++c) {
        wide.push_back({std::to_string(c), std::to_string(c), GridTrack::points(80)});
        row.cells.push_back(std::to_string(c));
    }
    Runtime app({.viewport = {300, 300}, .text = &text});
    take(app.mount([&] {
        return Column({Table("Wide", wide, {row},
                             {.node = {.id = "wide", .style = {.height = Dimension::points(200)}},
                              .virtual_rows = VirtualRows{app.virtual_layout("wide")},
                              .virtual_columns = true})})
            .id("root");
    }));
    take(app.update([](Change& c) { c.reveal_column("wide", "2500"); }));
    check(app.semantic(table_cell_id("wide", "row", "2500")) && app.inspection().elements.size() < 60,
          "A change must reach any column of a wide table");
    // Virtual columns need virtual rows and widths that are known without measuring.
    Session session;
    for (const auto& refused : {Table("T", {{"a", "A", GridTrack::points(50)}}, {{"r", {"1"}}},
                                      {.node = {.id = "t"}, .virtual_columns = true}),
                                Table("T", {{"a", "A"}}, {{"r", {"1"}}},
                                      {.node = {.id = "t"}, .virtual_rows = VirtualRows{}, .virtual_columns = true})})
        check(std::ranges::count(session.lower(refused).diagnostics, "table_virtual_columns", &Diagnostic::code) == 1,
              "Virtual columns without virtual rows or point widths must be refused");
}

// A collection given shared rows, from a computed value that outlives compositions, presents what one given the same
// rows as a vector does, before and after they change.
void shared_rows() {
    PlaceholderTextShaper text;
    enum class Kind { list, tree, table, selectable, grid, tree_table, virtual_grid };
    struct Page {
        Runtime app;
        Signal<std::string> chosen;
        Signal<int> version;
        Page(TextShaper& text, Kind kind, bool shared)
            : app({.viewport = {300, 300}, .text = &text}), chosen(app.state("chosen", std::string())),
              version(app.state("version", 0)) {
            take(app.command(Command("app.pick", "Pick").run([](Change&) {})));
            const auto mount = [&](auto make, auto compose) {
                const auto rows =
                    app.computed("rows", [make, version = version] { return share_rows(make(version.read())); });
                take(app.mount([this, shared, rows, compose] {
                    const VirtualRows near{app.virtual_layout("rows"), 31};
                    const Props node{.id = "rows", .style = {.height = Dimension::points(200)}};
                    const auto items = rows.read();
                    return Column({shared ? compose(items, node, near) : compose(*items, node, near)}).id("root");
                }));
            };
            // Version 1 drops rows above, version 2 also collapses every other branch.
            const auto keys = [](int version) {
                std::vector<std::string> made;
                for (int i = 0; i < 600; ++i)
                    if (!version || i < 3 || i > 6) made.push_back("r" + std::to_string(i));
                return made;
            };
            const auto note = [](const std::string& key) {
                return key.ends_with('1') ? std::string("a note that takes some lines") : std::string("note");
            };
            const std::vector<TableColumn> columns{{"name", "Name"}, {"note", "Note", GridTrack::points(90)}};
            const auto branches = [keys](int version, auto leaf) {
                std::vector<decltype(leaf(""))> made;
                for (const auto& key : keys(version)) {
                    auto row = leaf(key);
                    if (key.ends_with('0')) {
                        row.toggle_action = "app.pick";
                        row.expanded = version != 2 || key.ends_with("00");
                        row.children = {leaf(key + "-a"), leaf(key + "-b")};
                    }
                    made.push_back(std::move(row));
                }
                return made;
            };
            if (kind == Kind::list)
                mount(
                    [keys](int version) {
                        std::vector<ListItem> made;
                        for (const auto& key : keys(version))
                            made.push_back({key, key, "app.pick", key.ends_with('3')});
                        return made;
                    },
                    [](const auto& rows, Props node, VirtualRows near) {
                        return ListView("Rows", "r9", rows, {.node = node, .virtual_rows = near});
                    });
            else if (kind == Kind::tree)
                mount(
                    [branches](int version) {
                        return branches(version, [](const std::string& key) {
                            return TreeItem{.key = key, .label = key, .action = "app.pick"};
                        });
                    },
                    [](const auto& rows, Props node, VirtualRows near) {
                        return TreeView("Rows", MultipleSelection({"r9", "r10-a"}), rows,
                                        {.node = node, .virtual_rows = near});
                    });
            else if (kind == Kind::table || kind == Kind::selectable)
                mount(
                    [keys, note](int version) {
                        std::vector<TableRow> made;
                        for (const auto& key : keys(version)) made.push_back({key, {key, note(key)}});
                        return made;
                    },
                    [columns, kind, chosen = chosen](const auto& rows, Props node, VirtualRows near) {
                        const TableProps props{.node = node, .striped = true, .virtual_rows = near};
                        return kind == Kind::table ? Table("Rows", columns, rows, props)
                                                   : Table("Rows", bind(chosen), columns, rows, props);
                    });
            else if (kind == Kind::grid)
                mount(
                    [keys, note](int version) {
                        std::vector<DataGridRow> made;
                        for (const auto& key : keys(version)) made.push_back({key, {{key, "app.pick"}, {note(key)}}});
                        return made;
                    },
                    [columns](const auto& rows, Props node, VirtualRows near) {
                        return DataGrid("Rows", columns, rows, {.node = node, .virtual_rows = near});
                    });
            else if (kind == Kind::tree_table)
                mount(
                    [branches, note](int version) {
                        return branches(version, [note](const std::string& key) {
                            return TreeTableRow{.key = key, .cells = {{key}, {note(key)}}, .action = "app.pick"};
                        });
                    },
                    [columns](const auto& rows, Props node, VirtualRows near) {
                        return TreeTable("Rows", "r9", columns, rows,
                                         {.node = node, .striped = true, .virtual_rows = near});
                    });
            else
                mount(
                    [keys](int version) {
                        std::vector<VirtualItem> made;
                        for (const auto& key : keys(version)) made.push_back({key, key});
                        return made;
                    },
                    [](const auto& rows, Props node, VirtualRows near) {
                        return VirtualGrid(
                            "Rows", rows,
                            [](std::size_t i) {
                                return Box({},
                                           {.style = {.height = Dimension::points(20 + static_cast<float>(i % 7))}});
                            },
                            {.node = node, .layout = near.layout, .columns = 3, .estimate = 25});
                    });
        }
        std::vector<std::pair<std::string, Rect>> shown() const {
            std::vector<std::pair<std::string, Rect>> result;
            for (const auto& element : app.inspection().elements)
                if (element.id && element.geometry) result.emplace_back(*element.id, element.geometry->border_box);
            return result;
        }
    };
    for (const auto kind :
         {Kind::list, Kind::tree, Kind::table, Kind::selectable, Kind::grid, Kind::tree_table, Kind::virtual_grid}) {
        Page shared(text, kind, true), plain(text, kind, false);
        const auto both = [&](auto change, const std::string& when) {
            for (auto* page : {&shared, &plain}) take(page->app.update([&](Change& c) { change(*page, c); }));
            check(shared.shown() == plain.shown() && shared.app.focused() == plain.app.focused(),
                  "Shared rows must present what a vector of them does " + when + ", for collection " +
                      std::to_string(static_cast<int>(kind)));
        };
        check(shared.shown() == plain.shown() && !shared.shown().empty(), "Shared rows must present at first");
        for (const float y : {150.f, 4000.f, 1e6f, 2000.f})
            both([&](Page&, Change& c) { c.scroll("rows", {0, y}); }, "scrolled to " + std::to_string(y));
        both([](Page&, Change& c) { c.reveal_item("rows", "r500"); }, "with a row revealed");
        const auto top = [&] {
            const auto prefix = kind == Kind::table || kind == Kind::grid ? "rows-row-" : "rows-item-";
            for (const auto& [id, box] : shared.shown())
                if (id == std::string(prefix) + "r500") return box.origin.y;
            return -1.f;
        };
        const auto before = top();
        both([](Page& page, Change& c) { c.set(page.version, 1); }, "after rows leave");
        // Four items fewer above put a grid's items in other columns.
        check(kind == Kind::virtual_grid || std::abs(top() - before) < .1f,
              "Rows in view must stay when shared rows are replaced, for collection " +
                  std::to_string(static_cast<int>(kind)) + ": " + std::to_string(before) + " to " +
                  std::to_string(top()));
        both([](Page& page, Change& c) { c.set(page.version, 2); }, "after branches collapse");
        both([](Page& page, Change& c) { c.set(page.version, 0); }, "after everything returns");
        both([](Page&, Change& c) { c.scroll("rows", {0, 0}); }, "scrolled back");
    }
    // Rows equal their copies only, and a list of braces still means a vector.
    const auto rows = share_rows<ListItem>({{"a", "A", "app.pick"}});
    const auto copy = rows;
    check(rows == copy && rows != share_rows(*rows) && rows->size() == 1, "Shared rows must equal their copies");
    Session session;
    const ValidationContext commands{{"x"}};
    const auto braced = session.lower(
        Column({ListView("Rows", std::nullopt, {{"a", "A", "x"}, {"b", "B", "x"}}, {.node = {.id = "rows"}})}),
        commands);
    check(static_cast<bool>(braced),
          "Braced rows must still make a list: " + (braced ? "" : braced.diagnostics.front().message));
    // What is wrong with any row is found once for all of them, realized or not.
    std::vector<ListItem> repeated(500, {"same", "Same", "app.pick"});
    const auto refused = session.lower(ListView("Rows", std::nullopt, share_rows(std::move(repeated)),
                                                {.node = {.id = "rows"}, .virtual_rows = VirtualRows{}}));
    check(!refused && std::ranges::count(refused.diagnostics, "collection_keys", &Diagnostic::code) == 1,
          "Repeated keys must be reported once");
}

// Change::scroll goes to its offset in the rows the change leaves, whichever of them stood at the leading edge; without
// it the leading row stays in place.
void scroll_in_new_rows() {
    PlaceholderTextShaper text;
    const auto make = [](int first, int count) {
        std::vector<TableRow> rows;
        for (int i = first; i < first + count; ++i) rows.push_back({"r" + std::to_string(i), {std::to_string(i)}});
        return share_rows(std::move(rows));
    };
    struct List {
        Runtime app;
        Signal<SharedRows<TableRow>> rows;
        Signal<bool> shown;
        List(TextShaper& text, SharedRows<TableRow> first, bool follow, bool show = true)
            : app({.viewport = {300, 200}, .text = &text}), rows(app.state("rows", std::move(first))),
              shown(app.state("shown", show)) {
            take(app.mount([this, follow] {
                std::vector<Element> root;
                if (shown.read())
                    root.push_back(Table(
                        "Rows", {{"name", "Name"}}, rows.read(),
                        {.node = {.id = "rows", .style = {.height = Dimension::points(150)}},
                         .virtual_rows =
                             VirtualRows{.layout = app.virtual_layout("rows"), .estimate = 31, .follow_end = follow}}));
                return Column(std::move(root)).id("root");
            }));
        }
        float offset() const { return app.scroll("rows")->geometry.offset.y; }
        float end() const {
            const auto& geometry = app.scroll("rows")->geometry;
            return geometry.extent.height - app.scroll("rows")->viewport.height;
        }
        void change(std::optional<SharedRows<TableRow>> next, std::optional<float> to) {
            take(app.update([&](Change& c) {
                if (next) c.set(rows, *next);
                if (to) c.scroll("rows", {0, *to});
            }));
        }
    };
    const auto near = [](float a, float b) { return std::abs(a - b) < .1f; };
    List list(text, make(50, 50), false);
    list.change(make(0, 100), 0.f);
    check(list.offset() == 0, "A scroll to the current offset must hold in rows that keep the leading one, got " +
                                  std::to_string(list.offset()));
    list.change({}, 620.f);
    check(near(list.offset(), 620), "A scroll must reach its offset in the same rows");
    list.change(make(10, 90), 310.f);
    check(near(list.offset(), 310), "A scroll must reach its offset in new rows, got " + std::to_string(list.offset()));
    // The offset may lie past the end of the rows shown before it, and is clamped by the ones after it.
    list.change(make(10, 5), 0.f);
    list.change(make(10, 90), 1550.f);
    check(near(list.offset(), 1550), "New rows must bound the offset, got " + std::to_string(list.offset()));
    list.change(make(0, 200), 1e6f);
    check(list.offset() > 5000 && near(list.offset(), list.end()), "An offset past the end must stop at the new one");
    list.change({}, -5.f);
    check(list.offset() == 0, "A negative offset must stop at the start");
    // Without a request the leading row stays in place, after a request as before one.
    list.change(make(50, 50), 0.f);
    list.change(make(0, 100), {});
    check(near(list.offset(), 1550),
          "Without a scroll the leading row must stay, got " + std::to_string(list.offset()));
    // A wheel moves on from the row it was over.
    take(list.app.dispatch({1us, Scroll{{100, 100}, {0, 31}}}, CommandSource::pointer));
    check(near(list.offset(), 1581), "A wheel must move from what is shown, got " + std::to_string(list.offset()));
    // A collection that the same change shows, for the first time or again, goes there too.
    for (const bool before : {false, true}) {
        List late(text, make(0, 100), false, before);
        if (before) {
            late.change({}, 930.f);
            take(late.app.update([&](Change& c) { c.set(late.shown, false); }));
        }
        take(late.app.update([&](Change& c) {
            c.set(late.shown, true);
            c.scroll("rows", {0, 310});
        }));
        check(near(late.offset(), 310),
              "A scroll must reach a collection the change shows, got " + std::to_string(late.offset()));
    }
    // A scroll away from the end stops following it, and one to the end does not.
    List log(text, make(0, 100), true);
    log.change(make(0, 120), 0.f);
    check(log.offset() == 0, "A scroll must leave an end that is followed");
    log.change(make(0, 140), {});
    check(log.offset() == 0, "An end that was left must not be followed");
    List tail(text, make(0, 100), true);
    tail.change(make(0, 120), 1e6f);
    tail.change(make(0, 140), {});
    check(near(tail.offset(), tail.end()), "A scroll to the end must keep following it");
    check(!list.app.update([](Change& c) { c.scroll("missing", {0, 0}); }), "A missing scroll box must be reported");
}

struct Group {
    std::string_view name;
    void (*run)();
};
constexpr Group groups[] = {
    {"rows",
     [] {
         virtual_grid();
         virtual_rows();
         virtual_rows_far_apart();
         virtual_rows_under_a_sticky_header();
         rows_wider_than_the_viewport();
         virtual_loading();
         scroll_in_new_rows();
         shared_rows();
     }},
    {"tables", virtual_tables},
    {"table-columns",
     [] {
         virtual_columns(ColumnKind::table);
         virtual_column_limits();
     }},
    {"column-resizing", column_resizing},
    {"selectable-columns", [] { virtual_columns(ColumnKind::selectable); }},
    {"grid-columns", [] { virtual_columns(ColumnKind::grid); }},
    {"tree-columns", [] { virtual_columns(ColumnKind::tree); }},
};
} // namespace

int main(int argc, char** argv) {
    try {
        std::vector<std::string_view> chosen(argv + 1, argv + argc);
        for (const auto name : chosen)
            check(std::ranges::count(groups, name, &Group::name) == 1, "Unknown group " + std::string(name));
        for (const auto& group : groups) {
            if (!chosen.empty() && std::ranges::count(chosen, group.name) == 0) continue;
            group.run();
            std::cout << "Runtime collection group " << group.name << " passed\n";
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
