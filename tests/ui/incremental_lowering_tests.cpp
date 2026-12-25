#include <kumihimo/ui/runtime.hpp>
#include <kumihimo/ui/serialization.hpp>
#include "../check.hpp"
#include <algorithm>
#include <cstdint>
#include <iostream>
#include <map>
#include <random>
#include <string>
#include <utility>
#include <vector>

// A composition that holds elements of the one before it presents, or is rejected with, exactly what the same composition
// made anew does, wherever the held elements move.

namespace {
using namespace kumihimo;
using namespace kumihimo::authoring;
using kumihimo::test::check;

template<class T> T take(Result<T> result) {
    if (!result) throw std::runtime_error(result.diagnostics.front().code + ": " + result.diagnostics.front().message);
    return std::move(*result.value);
}

Element document(std::string root) {
    ValidationContext context{{"app.go", "app.off"}};
    return Document(
        take(load_document_with_sources(R"({"version":1,"root":)" + std::move(root) + "}", "part.json", context)));
}
// A node no document could hold where it is, so only the composition decides whether it is valid.
Element raw(UiNode node) { return Document(UiDocument{.root = std::move(node)}); }

// A composition: a held part, or a container made for each composition.
struct Plan {
    int part = -1;
    int container = 0;
    std::vector<Plan> children;
};

// An application that presents the plan it is given, holding each part it makes or making every element anew.
class App {
public:
    App(TextShaper& text, bool holds) : app_({.viewport = {240, 180}, .text = &text}), holds_(holds) {
        on_ = app_.state("on", false);
        off_ = app_.state("off", false);
        level_ = app_.state("level", 2);
        still_ = app_.state("still", 3);
        (void)take(app_.command(Command("app.go", "Go").run([](Change&) {})));
        (void)take(app_.command(Command("app.set", "Set").run([this](Change& change) {
            requested_.push_back(change.value().value_or(-1));
        })));
        (void)take(
            app_.command(Command("app.off", "Off").run([](Change&) {}).enabled(app_.computed("enabled", [off = *off_] {
                return !off.read();
            }))));
        (void)take(app_.mount([this](const Scope& root) { return Column({compose(root, plan_)}).id("root"); }));
    }
    static constexpr int parts = 28, scoped = 24;
    std::vector<Diagnostic> present(const Plan& plan, bool on, bool off, int level) {
        const auto accepted = std::exchange(plan_, plan);
        auto errors = app_.update([&](Change& change) {
                              change.set(*on_, on);
                              change.set(*off_, off);
                              change.set(*level_, level);
                          })
                          .diagnostics;
        if (!errors.empty()) plan_ = accepted;
        return errors;
    }
    Runtime& runtime() { return app_; }
    // What the presses on the held Slider requested.
    const std::vector<double>& requested() const { return requested_; }

private:
    Element compose(const Scope& root, const Plan& plan) {
        // A control over state of its own, whose command goes when it does.
        if (plan.part == scoped)
            return Column(ForEach(
                root, std::vector<int>{0}, [](int) { return ScopeKey("a"); },
                [](const Scope& row, int) { return Checkbox("Own", bind(row.state("done", false))).id("own"); }));
        if (plan.part >= 0) {
            if (!holds_) return make(plan.part);
            const auto found = held_.find(plan.part);
            return found != held_.end() ? found->second : held_.emplace(plan.part, make(plan.part)).first->second;
        }
        std::vector<Element> children;
        for (const auto& child : plan.children) children.push_back(compose(root, child));
        switch (plan.container) {
            case 0:
                return Column(std::move(children));
            case 1:
                return Row(std::move(children)).classes({"row"});
            case 2:
                return Toolbar("Tools", std::move(children), {.id = "tools"});
            case 3:
                return DragPreview(Point{5, 5}, std::move(children));
            default:
                return Card(std::move(children), {.title = "Card"});
        }
    }
    Element nested(int depth) {
        auto element = Text("Deep");
        for (int i = 1; i < depth; ++i) element = Column({std::move(element)});
        return element;
    }
    Element make(int part) {
        switch (part) {
            case 0:
                return Text("Plain").source({"app.cpp", {3, 9}});
            case 1:
                return Button("One", "app.go").id("one").classes({"first"});
            case 2:
                return Column({Button("Two", "app.off").id("two"), Text("Of two")}).id("pair");
            case 3:
                return Column({Checkbox("On", bind(*on_)).id("check").classes({"mark"}), Text("Beside")});
            case 4:
                return ListView("List", std::string("b"), {{"a", "A", "app.go"}, {"b", "B", "app.off"}},
                                {{.id = "list"}});
            case 5:
                return TreeView("Tree", std::string("leaf"),
                                {{.key = "branch",
                                  .label = "Branch",
                                  .action = "app.go",
                                  .toggle_action = "app.go",
                                  .expanded = true,
                                  .children = {{.key = "leaf", .label = "Leaf", .action = "app.go"}}},
                                 {.key = "last", .label = "Last", .action = "app.go"}},
                                {{.id = "tree"}});
            case 6:
                return Column({Slider("Level", bind(*level_), {0, 9, 1}, {.node = {.id = "level"}}), Text("Slides")});
            // Stands for a state that nothing changes.
            case 7:
                return authoring::detail::reusable_element(
                    Column({Text("Still"),
                            Slider("Still", bind(*still_), {0, 9, 1}, {.node = {.id = "still"}, .disabled = true})}));
            case 8:
                return document(R"({"type":"Box","id":"loaded","properties":{},"children":[
                    {"type":"Box","id":"loaded-go","properties":{},"events":{"activate":"app.off"},"children":[
                        {"type":"Text","properties":{"text":"Loaded"},"children":[]}]}]})");
            // An ID another part has.
            case 9:
                return Column({Text("Same").id("one")});
            // What only the whole document decides: references, anchors, layers and the actions of bound controls.
            case 10:
                return raw({.children = {
                                {.kind = NodeKind::text,
                                 .properties = {{"text", std::string("For")}, {"label_for", NodeReference{"two"}}}}}});
            case 11:
                return Column({Popup("one", {Text("Popup"), Button("In popup", "app.go").id("inner")},
                                     {.node = {.id = "popup"}, .open = true})});
            case 12:
                return Column({Menu("Menu", "one", {{.key = "more", .label = "More", .action = "app.go"}},
                                    {.node = {.id = "menu"}, .open = true})});
            case 13:
                return Column({Popup("inner", {Text("On a popup")}, {.node = {.id = "over"}, .open = true})});
            case 14:
                return Column(
                    {Modal({Button("In modal", "app.go").id("modal-go")}, {.node = {.id = "modal"}, .open = true})});
            case 15:
                return Column({Modal({Text("Second")}, {.node = {.id = "second"}, .open = true})});
            case 16:
                return Column({raw({.events = {{"activate", "state.on"}}})});
            case 25:
                return Column({raw({.events = {{"activate", "local.ia.done"}}})});
            case 26:
                return Column({Column({ListView("Held", std::nullopt, {{"a", "A", "app.go"}}, {{.id = "held"}})})});
            case 27:
                return Column({Slider("Set", 4, {0, 9, 1}, "app.set", {.node = {.id = "set"}})});
            // Valid or not by what holds them.
            case 17:
                return raw({.properties = {{"collection_role", std::string("list_item")}},
                            .children = {{.kind = NodeKind::text, .properties = {{"text", std::string("Item")}}}}});
            case 18:
                return nested(30);
            case 19:
                return nested(58);
            case 20:
                return Column({nested(3), Text("After")});
            // Two rows of one tree, the second below a row of a tree inside the first.
            case 21:
                return raw(tree_row("row-a", {}));
            case 22:
                return raw(tree_row("row-b", "row-a"));
            default:
                return Column({raw({.children = {{.properties = {{"collection_role", std::string("tree")}},
                                                  .children = {tree_row("inside", {})}}}})});
        }
    }
    static UiNode tree_row(std::string id, std::string parent) {
        UiNode row{.id = std::move(id),
                   .properties = {{"collection_role", std::string("tree_item")}, {"expanded", true}},
                   .events = {{"activate", "app.go"}, {"expand", "app.go"}, {"collapse", "app.go"}}};
        if (!parent.empty()) row.properties["tree_parent"] = NodeReference{parent};
        return row;
    }

    Runtime app_;
    bool holds_;
    std::vector<double> requested_;
    std::optional<Signal<bool>> on_, off_;
    std::optional<Signal<int>> level_, still_;
    std::map<int, Element> held_;
    Plan plan_;
};

// The semantic entries presented, whose handles name nodes by index alone, so two applications' compare.
std::vector<SemanticNode> entries(const Runtime& runtime) {
    auto nodes = runtime.inspection().semantics.nodes;
    for (auto& node : nodes) {
        node.node.tree = 0;
        if (node.labelled_by) node.labelled_by->tree = 0;
    }
    return nodes;
}

// A held and an anew application that follow the same steps.
struct Pair {
    PlaceholderTextShaper text;
    App holds{text, true}, anew{text, false};
    int accepted = 0, rejected = 0;
    // Copies of the last documents, which the next ones must not change.
    UiDocument held, made;

    void compare(const std::string& at) {
        const auto &a = holds.runtime(), &b = anew.runtime();
        check(a.presentation().tree.document() == b.presentation().tree.document(), "The document differs: " + at);
        check(a.inspection().elements == b.inspection().elements, "The inspected elements differ: " + at);
        check(entries(a) == entries(b), "The semantic entries differ: " + at);
        check(holds.requested() == anew.requested(), "The requests differ: " + at);
        check(a.frame().commands == b.frame().commands, "The frame differs: " + at);
    }
    bool step(const Plan& plan, bool on, bool off, int level, const std::string& at) {
        const auto errors = holds.present(plan, on, off, level);
        check(errors == anew.present(plan, on, off, level), "The diagnostics differ: " + at);
        ++(errors.empty() ? accepted : rejected);
        compare(at);
        check(held == made, "An earlier document changed: " + at);
        held = holds.runtime().presentation().tree.document();
        made = anew.runtime().presentation().tree.document();
        return errors.empty();
    }
};

Plan part(int index) { return {.part = index}; }
Plan column(std::vector<Plan> children) { return {.children = std::move(children)}; }

void directed() {
    Pair pair;
    const auto step = [&](const Plan& plan, bool valid, const std::string& at) {
        check(pair.step(plan, false, false, 2, at) == valid, "The composition's validity differs: " + at);
    };
    // Each held part stands alone first, so the next composition takes it.
    step(column({part(1), part(11)}), true, "popup");
    step(column({part(11), part(1), part(13)}), false, "an anchor inside a moved popup");
    step(column({part(12), part(0), part(1)}), true, "menu");
    step(column({part(14)}), true, "modal");
    step(column({part(15)}), true, "another modal");
    step(column({part(14), part(2)}), true, "a modal again");
    step(column({part(15), part(14)}), false, "two modals");
    step(column({part(2), part(10)}), true, "label");
    step(column({part(0), part(10)}), false, "a label without its control");
    step(column({part(3), part(16)}), true, "an action of a bound control");
    step(column({part(0), part(16)}), true, "an action the runtime keeps");
    step(column({part(App::scoped), part(25)}), true, "an action of a scope");
    step(column({part(0), part(25)}), true, "an action of a scope that goes");
    step(column({part(25), part(0)}), false, "an action without its scope");
    step(column({part(1)}), true, "an ID");
    step(column({part(9)}), true, "the same ID");
    step(column({part(9), part(0), part(1)}), false, "an ID twice");
    step(column({part(4)}), true, "list");
    // Parts stand as deep first, since one that moves deeper is lowered again.
    step(column({column({part(26), part(1)})}), true, "a list inside a part");
    step(column({{.container = 2, .children = {part(26)}}}), false, "a held list in a toolbar");
    step(column({{.container = 3, .children = {part(26)}}}), false, "a held list in a drag preview");
    step(column({{.container = 4, .children = {part(26), part(1)}}}), true, "a held list in a card");
    step(column({{.container = 3, .children = {part(1)}}}), false, "a held control in a drag preview");
    step(column({part(19)}), true, "deep");
    step(column({column({column({column({column({part(19)})})})})}), true, "as deep as a document");
    step(column({column({column({column({column({column({part(19)})})})})})}), false, "too deep");
    step(column({part(8), part(0)}), true, "loaded");
    check(pair.step(column({part(0), part(8)}), false, true, 2, "a loaded control disabled"),
          "A disabled loaded control must be presented");
    check(pair.step(column({part(8), part(0)}), false, false, 2, "a loaded control enabled"),
          "An enabled loaded control must be presented");
}

void random_compositions(std::uint32_t seeds) {
    int accepted = 0, rejected = 0;
    for (std::uint32_t seed = 0; seed < seeds; ++seed) {
        std::mt19937 random(seed);
        const auto below = [&](int count) { return static_cast<int>(random() % static_cast<unsigned>(count)); };
        Pair pair;
        // Mostly parts used once, which can be presented together, and now and then any.
        const auto choose = [&] { return part(below(8) ? below(10) == 9 ? 27 : below(9) : below(App::parts)); };
        std::vector<Plan> tops;
        for (int i = 0; i < 12; ++i) {
            const auto at = "seed " + std::to_string(seed) + ", step " + std::to_string(i);
            const auto before = tops;
            const int edits = 1 + below(3);
            for (int edit = 0; edit < edits; ++edit) {
                const auto place = tops.begin() + below(static_cast<int>(tops.size()) + 1);
                switch (below(5)) {
                    case 0:
                    case 1:
                        tops.insert(place, choose());
                        break;
                    case 2:
                        if (place != tops.end()) tops.erase(place);
                        break;
                    case 3:
                        if (!tops.empty()) std::shuffle(tops.begin(), tops.end(), random);
                        break;
                    default:
                        if (place != tops.end()) *place = Plan{.container = below(5), .children = {*place, choose()}};
                }
            }
            if (!pair.step({.children = tops}, below(2) == 0, below(3) == 0, below(9), at)) tops = before;
            // Input reaches the same control, whose bound state and look follow it.
            for (const auto id : {"check", "one"}) {
                auto a = pair.holds.runtime().activate(id), b = pair.anew.runtime().activate(id);
                check(a.diagnostics == b.diagnostics, "Activation differs: " + at);
            }
            Point at_pointer{static_cast<float>(below(240)), static_cast<float>(below(180))};
            if (const auto level =
                    resolve_target(pair.anew.runtime().inspection(), AuthorIdTarget{below(2) ? "level" : "set"});
                level && below(4))
                if (const auto& shown = pair.anew.runtime().inspection().elements[level.value->index].geometry)
                    at_pointer = {shown->border_box.origin.x + static_cast<float>(below(60)),
                                  shown->border_box.origin.y + static_cast<float>(below(30))};
            for (auto* app : {&pair.holds, &pair.anew}) {
                const auto send = [&](auto event) {
                    (void)take(
                        app->runtime().dispatch({std::chrono::microseconds(i + 1), event}, CommandSource::pointer));
                };
                send(PointerMove{{1}, at_pointer});
                send(PointerDown{{1}, at_pointer});
                send(PointerUp{{1}, at_pointer});
            }
            pair.compare(at + ", after input");
        }
        accepted += pair.accepted;
        rejected += pair.rejected;
    }
    std::cout << accepted << " accepted, " << rejected << " rejected\n";
    check(accepted > rejected && rejected > 0, "The compositions must be both accepted and rejected");
}
} // namespace

int main(int count, char** arguments) {
    try {
        directed();
        random_compositions(count > 1 ? static_cast<std::uint32_t>(std::stoul(arguments[1])) : 20);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
