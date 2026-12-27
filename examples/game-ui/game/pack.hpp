// What the player carries: the game's data and its rule for a move, which know nothing of the UI.
#pragma once

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace game {

struct Item {
    std::string id, name, kind, about;
    bool operator==(const Item&) const = default;
};
// A place for one item. Equipment takes one kind; the pack's own slots, whose `takes` is empty, take every kind.
struct Slot {
    std::string id, takes;
    std::optional<Item> item;
    bool operator==(const Slot&) const = default;
};

struct Pack {
    std::vector<Slot> slots;
    bool operator==(const Pack&) const = default;

    const Slot* find(std::string_view id) const {
        const auto at = std::ranges::find(slots, id, &Slot::id);
        return at == slots.end() ? nullptr : &*at;
    }
    // Moving onto an item exchanges the two, so each must fit where the other was.
    static bool allows(const Slot& source, const Slot& target) {
        const auto fits = [](const Item& item, const Slot& slot) {
            return slot.takes.empty() || slot.takes == item.kind;
        };
        return &source != &target && source.item && fits(*source.item, target) &&
               (!target.item || fits(*target.item, source));
    }
    bool allows(std::string_view from, std::string_view to) const {
        const auto *source = find(from), *target = find(to);
        return source && target && allows(*source, *target);
    }
    Pack moved(std::string_view from, std::string_view to) const {
        auto next = *this;
        if (allows(from, to))
            std::swap(std::ranges::find(next.slots, from, &Slot::id)->item,
                      std::ranges::find(next.slots, to, &Slot::id)->item);
        return next;
    }
};

inline const std::vector<std::string> item_kinds{"weapon", "light", "charm", "supply"};
inline constexpr int pack_slots = 2000;

inline Pack starting_pack() {
    Pack pack;
    for (int i = 1; i <= pack_slots; ++i) pack.slots.push_back({"pack-" + std::to_string(i), "", {}});
    for (const auto* kind : {"weapon", "light", "charm"}) pack.slots.push_back({kind, kind, {}});
    const auto put = [&](std::string_view slot, Item item) {
        std::ranges::find(pack.slots, slot, &Slot::id)->item = std::move(item);
    };
    put("pack-1", {"staff", "Staff", "weapon", "Ash wood with an iron foot, for ice and for wolves."});
    put("pack-2", {"axe", "Axe", "weapon", "Cuts wood for a signal fire."});
    put("pack-3", {"torch", "Torch", "light", "Burns for one night."});
    put("pack-10", {"bread", "Bread", "supply", "Two days old and still good."});
    put("pack-40", {"bell", "Bell", "charm", "Rings when the wind turns."});
    // What was picked up along the road, one in every third slot past the first screens.
    const std::vector<std::string> finds{"Shell", "Feather", "Coin", "Pebble", "Pine cone"};
    for (int i = 60; i <= pack_slots; i += 3) {
        const auto number = std::to_string(i);
        put("pack-" + number, {"find-" + number, finds[static_cast<std::size_t>(i / 3) % finds.size()], "supply",
                               "Found on day " + number + "."});
    }
    put("light", {"lantern", "Lantern", "light", "It has never gone out."});
    return pack;
}

} // namespace game
