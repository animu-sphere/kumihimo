#pragma once

#include <kumihimo/input/focus.hpp>
#include <kumihimo/style/color.hpp>
#include <utility>

namespace kumihimo {

struct PopupDispatchResult {
    bool dismiss = false; // Host closes the controlled Popup at its next update.
    bool consumed = false;
    std::optional<NodeHandle> focus; // Apply through FocusDispatcher in this snapshot.
    bool operator==(const PopupDispatchResult&) const = default;
};

// One non-modal popup, identified by a stable author ID. Refresh on every accepted
// snapshot, including closed ones. Dispatch before ordinary pointer/focus routing.
class PopupDispatcher final {
public:
    explicit PopupDispatcher(std::string id) : id_(std::move(id)) {}
    Result<PopupDispatchResult> refresh(const HitTestInput&);
    Result<PopupDispatchResult> dispatch(const HitTestInput&, const InputEvent&);

private:
    PopupDispatchResult update(const HitTestInput&);
    std::string id_;
    std::optional<std::string> anchor_;
    bool open_ = false;
    std::optional<std::chrono::microseconds> timestamp_;
};

struct MenuDispatchResult {
    bool dismiss = false;
    bool consumed = false;
    std::optional<NodeHandle> focus;
    std::optional<Point> open_at; // Host publishes an open ContextMenu at this root-logical position.
    bool operator==(const MenuDispatchResult&) const = default;
};

// Single-level Menu/ContextMenu routing before ordinary pointer/focus dispatch.
// Item activation stays on the ordinary command path; close after accepted execution.
class MenuDispatcher final {
public:
    explicit MenuDispatcher(std::string id) : id_(std::move(id)), popup_(id_) {}
    Result<MenuDispatchResult> refresh(const HitTestInput&);
    Result<MenuDispatchResult> dispatch(const HitTestInput&, const InputEvent&, std::optional<NodeHandle> focused = {});

private:
    std::string id_;
    PopupDispatcher popup_;
};

struct MenuBarDispatchResult {
    bool dismiss = false; // Host closes the open menu and its submenus, and publishes the closed view.
    bool consumed = false;
    std::optional<NodeHandle> focus; // Apply through FocusDispatcher in this snapshot.
    std::optional<std::string> open; // Host opens this menu, closing any other: execute `action`.
    // The activate action of the `open` menu's trigger or, without `open`, of a submenu item: execute it to
    // open that item's submenu, or to close it while it is open.
    std::optional<ActionRequest> action;
    bool operator==(const MenuBarDispatchResult&) const = default;
};

// One MenuBar, identified by its bar's stable author ID; menu <key> has the trigger <id>-<key> and the
// popup <id>-<key>-menu, and a submenu item <menu>-item-<item> has the popup <menu>-item-<item>-menu.
// Refresh on every accepted snapshot, including closed ones, and dispatch before ordinary pointer/focus
// routing, passing current-snapshot focus. The dispatcher remembers the last focused control outside every bar
// and its own menus that has an author ID, its origin. With several bars, each answers F10: apply the answer of the
// one that dismisses, else of the one with the focus, else of the first that consumed it.
// - Refresh: opening a menu, or switching to another, requests its first eligible item's focus. Closing
//   requests the origin's focus, or the trigger's when the origin is gone or after Escape. A submenu opened
//   from the keyboard requests its first eligible item's focus, and closing one from the keyboard requests
//   its item's; submenus opened or closed by the pointer keep the hovered item's focus. An open menu whose
//   trigger became ineligible, an open submenu whose item or popup became ineligible, or a bar that
//   vanished while open, returns dismissal.
// - Closed: nonrepeating unmodified F10 focuses the first eligible trigger, or returns to the origin from
//   the bar. On a focused trigger, Down (key or Navigate) returns `open` for it; Escape and Cancel return
//   to the origin. Left/Right, Home/End and Tab move as in a toolbar; Enter, Space and Activate request the
//   trigger's ordinary command, and so does a press on a trigger.
// - Open: Right and Activate on a submenu item return its `action` to open its submenu, or focus its first
//   item while it is open. Left in a submenu returns the action that closes it. Otherwise Left/Right (keys
//   or Navigate) on the open menu, its submenus or a trigger return the previous or next eligible menu as
//   `open`, wrapping. Hovering another eligible trigger, or a primary press on it, returns it as `open`.
//   Hovering an item requests its focus and returns the action that shows its submenu, or closes the
//   submenu open at its level; a primary press on a submenu item opens its submenu and is consumed.
//   Escape and Cancel close the innermost submenu, or return consumed dismissal with the trigger's focus.
//   A press on the open trigger, a press outside the bar and the open menus, and F10 return consumed
//   dismissal with the origin's focus. Tab/Shift-Tab, FocusNext and FocusPrevious return unconsumed
//   dismissal with the trigger's focus: publish the closed view, then forward the command. Up/Down and
//   Home/End stay on the ordinary path; beside an open submenu they first return its unconsumed closing
//   action: run it, then forward the movement. Command activation stays on the ordinary path; close after
//   an accepted command.
class MenuBarDispatcher final {
public:
    explicit MenuBarDispatcher(std::string id) : id_(std::move(id)) {}
    Result<MenuBarDispatchResult> refresh(const HitTestInput&);
    Result<MenuBarDispatchResult> dispatch(const HitTestInput&, const InputEvent&,
                                           std::optional<NodeHandle> focused = {});

private:
    MenuBarDispatchResult update(const HitTestInput&);
    std::string id_;
    std::optional<std::string> open_;   // Key of the menu shown in the last accepted snapshot.
    std::vector<std::string> path_;     // Item keys of its open submenus, outermost first.
    std::optional<std::string> origin_; // Author ID of the last focused control outside the bar.
    bool to_trigger_ = false;           // The next closure focuses the trigger instead of the origin.
    bool quiet_ = false;                // The pointer requested the next submenu change: keep focus.
    bool present_ = false;              // The bar was in the last accepted snapshot.
    std::optional<std::chrono::microseconds> timestamp_;
};

struct ComboBoxDispatchResult {
    bool dismiss = false; // Host closes the list and publishes the closed view.
    bool consumed = false;
    std::optional<NodeHandle> focus; // Apply through FocusDispatcher in this snapshot.
    bool open = false;               // Host opens the list, as its toggle command would.
    bool operator==(const ComboBoxDispatchResult&) const = default;
};

// One select-only ComboBox, identified by its trigger's stable author ID; its list is <id>-list.
// Refresh on every accepted snapshot and dispatch before ordinary pointer/focus routing. Opening
// requests the selected option's focus, else the first eligible option. Option and trigger
// activation stay on the ordinary command path; close after an accepted selection.
class ComboBoxDispatcher final {
public:
    explicit ComboBoxDispatcher(std::string id) : id_(std::move(id)), popup_(id_ + "-list") {}
    Result<ComboBoxDispatchResult> refresh(const HitTestInput&);
    Result<ComboBoxDispatchResult> dispatch(const HitTestInput&, const InputEvent&,
                                            std::optional<NodeHandle> focused = {});

private:
    std::string id_;
    PopupDispatcher popup_;
};

struct SearchableComboBoxDispatchResult {
    bool dismiss = false; // Host closes the list and publishes the closed view.
    bool consumed = false;
    std::optional<NodeHandle> focus;     // Apply through FocusDispatcher in this snapshot.
    bool open = false;                   // Host opens the list, as its toggle command would.
    std::optional<std::string> active;   // Host makes this option key active and publishes.
    std::optional<ActionRequest> action; // The active option's selection; execute it to choose.
    bool operator==(const SearchableComboBoxDispatchResult&) const = default;
};

// One SearchableComboBox, identified by its field's stable author ID; its list is <id>-list. Refresh on
// every accepted snapshot and dispatch before ordinary pointer, text and focus routing, passing
// current-snapshot focus. Focus stays in the field: options take none, and the active option is the
// listbox's selected option. While the list is closed, Down or Alt+Down on the focused field and a
// primary press on <id>-arrow return `open`. While it is open, Up/Down (and gamepad Navigate up/down) on
// the focused field return the next or previous enabled option as `active` without wrapping, starting from
// the first or last; Enter or Activate returns the active option's activate `action`; pointer hover over an
// enabled option returns it as `active`. Escape, Cancel, Alt+Up, a press on <id>-arrow and presses outside
// the field and list return consumed dismissal; Tab/Shift-Tab, FocusNext and FocusPrevious return
// unconsumed dismissal. Presses elsewhere on the field stay ordinary input, so the host places the caret.
// Text editing and Home/End stay with the field's ordinary editing.
class SearchableComboBoxDispatcher final {
public:
    explicit SearchableComboBoxDispatcher(std::string id) : id_(std::move(id)), popup_(id_ + "-list") {}
    Result<SearchableComboBoxDispatchResult> refresh(const HitTestInput&);
    Result<SearchableComboBoxDispatchResult> dispatch(const HitTestInput&, const InputEvent&,
                                                      std::optional<NodeHandle> focused = {});

private:
    std::string id_;
    PopupDispatcher popup_;
};

// Keyboard and gamepad adjustment per press inside a ColorPicker panel.
struct ColorPickerSteps {
    double hue = 5;           // Degrees, on the hue strip.
    double saturation = 0.05; // Left/Right on the area.
    double value = 0.05;      // Up/Down on the area.
};

struct ColorPickerDispatchResult {
    bool dismiss = false; // Host closes the panel and publishes the closed view.
    bool consumed = false;
    std::optional<NodeHandle> focus;     // Apply through FocusDispatcher in this snapshot.
    bool open = false;                   // Host opens the panel, as its toggle command would.
    std::optional<HsvColor> color;       // Requested color; execute `action` with it.
    std::optional<ActionRequest> action; // The area or hue strip command for `color`.
    bool operator==(const ColorPickerDispatchResult&) const = default;
};

// One ColorPicker, identified by its trigger's stable author ID; its panel is <id>-panel. Refresh
// on every accepted snapshot and dispatch before ordinary pointer/focus routing, passing the
// host's accepted color that the snapshot presents. Opening focuses the area. A primary press on
// the area or hue strip focuses it and captures the pointer; moves and the release request the
// color under the pointer over the control's content box. On the focused area, Left/Right adjust
// saturation and Up/Down value; on the hue strip, Left/Down and Right/Up adjust hue, Home/End
// select 0 and 360. Requested values clamp to their ranges and are rounded to 0.0001 (saturation,
// value) or 0.01 degrees (hue); unchanged values request nothing. Tab moves between the area and
// strip and, past either end, closes and continues from the trigger. Enter/Activate, Escape,
// Cancel, Alt+Up and an outside press close and focus the trigger; Alt+Down on the focused
// trigger opens. Changes apply as requested; closing does not revert them.
class ColorPickerDispatcher final {
public:
    explicit ColorPickerDispatcher(std::string id, ColorPickerSteps steps = {})
        : id_(std::move(id)), steps_(steps), popup_(id_ + "-panel") {}
    Result<ColorPickerDispatchResult> refresh(const HitTestInput&);
    Result<ColorPickerDispatchResult> dispatch(const HitTestInput&, const InputEvent&,
                                               std::optional<NodeHandle> focused, HsvColor current);
    bool dragging() const noexcept { return drag_.has_value(); }
    void reset() noexcept { drag_.reset(); }

private:
    struct Drag {
        PointerId pointer;
        bool hue = false;
    };
    std::string id_;
    ColorPickerSteps steps_;
    PopupDispatcher popup_;
    std::optional<Drag> drag_;
};

struct TooltipDispatchResult {
    bool visible = false; // Host passes this to Tooltip's controlled open prop.
    bool operator==(const TooltipDispatchResult&) const = default;
};

// Immediate hover OR keyboard/gamepad focus, including anchor descendants.
// Cancel/Escape or a press suppresses it until both hover and focus have left.
class TooltipDispatcher final {
public:
    explicit TooltipDispatcher(std::string anchor) : anchor_(std::move(anchor)) {}
    Result<TooltipDispatchResult> refresh(const HitTestInput&, std::optional<NodeHandle> focused = {});
    Result<TooltipDispatchResult> dispatch(const HitTestInput&, const InputEvent&,
                                           std::optional<NodeHandle> focused = {});

private:
    TooltipDispatchResult update(const HitTestInput&, std::optional<NodeHandle>);
    std::string anchor_;
    std::optional<Point> pointer_;
    std::optional<PointerId> pointer_id_;
    bool suppressed_ = false;
    std::optional<std::chrono::microseconds> timestamp_;
};

} // namespace kumihimo
