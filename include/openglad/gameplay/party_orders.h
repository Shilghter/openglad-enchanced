#pragma once
#include <cstdint>
class GameWorld;
class walker;
namespace og::sim {
enum class PartyOrder : std::uint8_t { None = 0, Follow = 1, Guard = 2, ActAtWill = 3 };
struct PartyOrderState {
    bool enabled = false;
    PartyOrder order = PartyOrder::None;
    short x = 0, y = 0;
    short floor = 0;
    bool operator==(const PartyOrderState&) const = default;
};
void set_party_orders_enabled(GameWorld&, bool);
void apply_party_order(GameWorld&, PartyOrder, walker& hero);
void update_party_order_members(GameWorld&);
bool party_order_tick(GameWorld&, walker&);
bool party_order_allows_special(GameWorld&, walker&);
bool party_order_allows_step(GameWorld&, walker&, float x, float y);
}
