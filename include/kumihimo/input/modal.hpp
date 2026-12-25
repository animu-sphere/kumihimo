#pragma once

#include <kumihimo/input/focus.hpp>
#include <utility>

namespace kumihimo {

struct ModalDispatchResult {
    bool active = false;  // The top Modal: the only one that takes input.
    bool dismiss = false; // Host closes the controlled value, then refreshes.
    bool consumed = false;
    bool reset_pointer = false;      // Cancel ordinary presses on open/close/dismiss.
    std::optional<NodeHandle> focus; // Apply in the supplied snapshot.
    bool operator==(const ModalDispatchResult&) const = default;
};

// Host-owned policy for one Modal. Modals stack in tree preorder and only the top one is active; one covered by a later
// Modal stays open without taking input or asking to be dismissed. Refresh closed views too, passing current
// focus to remember its stable author ID. Dispatch before ordinary event routing.
class ModalDispatcher final {
public:
    explicit ModalDispatcher(std::string id) : id_(std::move(id)) {}
    Result<ModalDispatchResult> refresh(const HitTestInput&, std::optional<NodeHandle> focused = {});
    Result<ModalDispatchResult> dispatch(const HitTestInput&, const InputEvent&,
                                         std::optional<NodeHandle> focused = {});
    // Whether the last accepted view presented the Modal, active or covered by another.
    bool open() const { return open_; }

private:
    ModalDispatchResult update(const HitTestInput&, std::optional<NodeHandle>);
    std::string id_;
    std::optional<std::string> restore_;
    bool open_ = false;    // Presented, active or covered.
    bool active_ = false;  // On top of the stack.
    bool entered_ = false; // It was active, so focus has been inside, since it opened.
    std::optional<std::chrono::microseconds> timestamp_;
};

} // namespace kumihimo
