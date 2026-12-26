#pragma once

#include <kumihimo/input/drag_drop.hpp>

namespace kumihimo::detail {

// Routes a scope that passed validate(), for an owner that checks each scope once and passes the same one with every
// input. The other arguments are checked as in the dispatcher's own calls.
struct CheckedDragDrop {
    static Result<DragDropDispatchResult> dispatch(DragDropDispatcher& dispatcher, const HitTestInput& input,
                                                   const DragDropScope& scope, const InputEvent& event) {
        return dispatcher.route(input, scope, event, true);
    }
    static Result<DragDropDispatchResult> refresh(DragDropDispatcher& dispatcher, const HitTestInput& input,
                                                  const DragDropScope& scope) {
        return dispatcher.follow(input, scope, true);
    }
};

} // namespace kumihimo::detail
