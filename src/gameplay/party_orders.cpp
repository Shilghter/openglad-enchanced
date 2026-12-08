#include <openglad/gameplay/party_orders.h>
#include <openglad/gameplay/game_world.h>
#include <openglad/gameplay/walker.h>
#include <openglad/gameplay/statistics.h>
#include <openglad/core/constants.h>
#include <cmath>

namespace og::sim {
namespace {
walker* hero_for(GameWorld& world) {
    for (const auto& ob : world.oblist)
        if (ob && ob->user() == 0 && !ob->dead() && !ob->hidden() && !ob->dormant()) return ob.get();
    return nullptr;
}
bool member(const GameWorld& world, const walker& w, const walker* hero) {
    return &w != hero && w.query_order() == Order::Living && w.myguy &&
        w.user() == -1 && w.act_type() != ACT_CONTROL && w.act_type() != ACT_SIT &&
        !w.dead() && !w.hidden() && !w.dormant() &&
        (hero ? w.is_friendly(hero) : w.is_friendly_to_team(static_cast<unsigned char>(world.my_team)));
}
bool anchor(GameWorld& world, walker& w, float& x, float& y, short& floor) {
    const auto& order = world.party_orders;
    if (!order.enabled || (order.order != PartyOrder::Follow && order.order != PartyOrder::Guard)) return false;
    walker* hero = hero_for(world);
    if (!member(world, w, hero)) return false;
    if (order.order == PartyOrder::Follow) {
        if (!hero) return false;
        x = hero->xpos(); y = hero->ypos(); floor = hero->floor();
    }
    else { x = order.x; y = order.y; floor = order.floor; }
    return true;
}
float distance(float x, float y, float ax, float ay) { return std::fabs(x-ax) + std::fabs(y-ay); }
bool forced(const walker& w) {
    if (w.stats()->commands.empty()) return false;
    const auto& c = w.stats()->commands.front();
    return c.forced && (c.commandtype == COMMAND_WALK || c.commandtype == COMMAND_FOLLOW);
}
void clear_voluntary(walker& w, bool supersede_follow = false) {
    auto& commands = w.stats()->commands;
    if (supersede_follow) {
        // A newly issued party order replaces Yo, but not forced reactions.
        commands.remove_if([](const auto& c) {
            return !c.forced || c.commandtype != COMMAND_WALK;
        });
    } else {
        auto end = commands.begin();
        while (end != commands.end() && end->forced &&
               (end->commandtype == COMMAND_WALK || end->commandtype == COMMAND_FOLLOW)) ++end;
        commands.erase(end, commands.end());
    }
    w.set_current_weapon(w.default_weapon());
    w.set_leader(nullptr);
}
}
void set_party_orders_enabled(GameWorld& world, bool enabled) {
    world.party_orders = {};
    world.party_orders.enabled = enabled;
    for (const auto& ob : world.oblist) if (ob) {
        if (ob->party_regrouping()) {
            ob->path_to_foe.clear();
            ob->set_path_check_counter(0);
        }
        ob->set_party_regrouping(false);
        ob->set_party_order_eligible(false);
    }
}
void apply_party_order(GameWorld& world, PartyOrder order, walker& hero) {
    if (!world.party_orders.enabled || order == PartyOrder::None) return;
    world.party_orders.order = order;
    if (hero.action() == ACTION_FOLLOW) hero.set_action(0);
    if (order == PartyOrder::Guard) {
        world.party_orders.x = static_cast<short>(hero.xpos());
        world.party_orders.y = static_cast<short>(hero.ypos());
        world.party_orders.floor = hero.floor();
    }
    for (const auto& ob : world.oblist) if (ob && member(world, *ob, &hero)) {
        clear_voluntary(*ob, true);
        ob->path_to_foe.clear();
        ob->set_foe(nullptr);
        const bool returning = (order == PartyOrder::Follow || order == PartyOrder::Guard) &&
            (ob->floor() != hero.floor() || distance(ob->xpos(), ob->ypos(), hero.xpos(), hero.ypos()) > 4 * GRID_SIZE);
        ob->set_party_regrouping(returning);
        ob->set_path_check_counter(0);
        if (ob->action() == ACTION_FOLLOW) ob->set_action(0);
    }
}
void update_party_order_members(GameWorld& world) {
    if (!world.party_orders.enabled) return;
    walker* hero = hero_for(world);
    const bool active = world.party_orders.order == PartyOrder::Follow || world.party_orders.order == PartyOrder::Guard;
    for (const auto& ob : world.oblist) {
        if (!ob) continue;
        const bool eligible = active && member(world, *ob, hero) &&
            (hero || world.party_orders.order == PartyOrder::Guard);
        if (eligible == ob->party_order_eligible()) continue;
        ob->set_party_order_eligible(eligible);
        if (!eligible) {
            ob->set_party_regrouping(false);
            ob->path_to_foe.clear();
            continue;
        }
        if (ob->action() == ACTION_FOLLOW) ob->set_action(0);
        float x, y; short floor;
        if (anchor(world, *ob, x, y, floor) &&
            (ob->floor() != floor || distance(ob->xpos(), ob->ypos(), x, y) > 4 * GRID_SIZE)) {
            clear_voluntary(*ob);
            ob->set_foe(nullptr);
            ob->path_to_foe.clear();
            ob->set_path_check_counter(0);
            ob->set_party_regrouping(true);
        }
    }
}
bool party_order_tick(GameWorld& world, walker& w) {
    float x, y; short floor;
    if (!anchor(world, w, x, y, floor)) {
        return world.party_orders.enabled && world.party_orders.order == PartyOrder::Follow &&
            !hero_for(world) && member(world, w, nullptr) && !forced(w);
    }
    if (forced(w)) return false;
    const float d = distance(w.xpos(), w.ypos(), x, y);
    if (!w.party_regrouping() && (w.floor() != floor || d > 8 * GRID_SIZE || (!w.foe() && d > 4 * GRID_SIZE))) {
        w.set_party_regrouping(true);
        clear_voluntary(w);
        w.set_foe(nullptr);
        w.path_to_foe.clear();
        w.set_path_check_counter(0);
    }
    if (!w.party_regrouping()) return false;
    if (w.floor() == floor && d <= 4 * GRID_SIZE) {
        w.set_party_regrouping(false);
        w.path_to_foe.clear();
        return false;
    }
    w.set_path_check_counter(w.path_check_counter() - 1);
    if (w.path_check_counter() <= 0) {
        w.set_path_check_counter(20);
        w.path_to_foe.clear();
        // Probe at most two of the center and 24 diamond cells per replan.
        // Rotating the start visits each cell even when the flag is enclosed.
        const unsigned start = (world.level_tick_count() / 20u + w.entity_id()) % 25u;
        if ((start == 0u || (start + 1u) % 25u == 0u) && x >= 0 && y >= 0 &&
            world.floor_landing_clear(&w, x, y, floor))
            w.find_path_to_point(static_cast<short>(x), static_cast<short>(y), floor);
        unsigned index = 1;
        for (int radius = 1; radius <= 3 && w.path_to_foe.empty(); ++radius) {
            for (int dx = -radius; dx <= radius && w.path_to_foe.empty(); ++dx) {
                const int dy = radius - std::abs(dx);
                for (int sign : {-1, 1}) {
                    if (dy == 0 && sign == 1) continue;
                    const unsigned candidate = index++;
                    if (candidate != start && candidate != (start + 1u) % 25u) continue;
                    const float tx = x + static_cast<float>(dx * GRID_SIZE);
                    const float ty = y + static_cast<float>(sign * dy * GRID_SIZE);
                    if (tx < 0 || ty < 0 || !world.floor_landing_clear(&w, tx, ty, floor)) continue;
                    w.find_path_to_point(static_cast<short>(tx), static_cast<short>(ty), floor);
                    if (!w.path_to_foe.empty()) break;
                }
            }
        }
    }
    if (w.path_to_foe.empty()) return false;
    clear_voluntary(w);
    w.set_foe(nullptr);
    w.set_party_return_step(true);
    w.follow_path_to_foe();
    w.set_party_return_step(false);
    return true;
}
bool party_order_allows_special(GameWorld& world, walker& w) {
    float x, y; short floor;
    if (!anchor(world, w, x, y, floor)) return true;
    // These stock first slots move the caster by teleport, tunnel or blink.
    return w.current_special() != 1 ||
        (w.family() != FAMILY_MAGE &&
         w.family() != FAMILY_SKELETON && w.family() != FAMILY_FAERIE &&
         w.family() != FAMILY_ARCHMAGE);
}
bool party_order_allows_step(GameWorld& world, walker& w, float dx, float dy) {
    float x, y; short floor;
    if (!anchor(world, w, x, y, floor) || forced(w) || w.party_return_step()) return true;
    // Regrouping movement follows only a planned route; failed replans may
    // still permit defense, but AI retries must not wander off route.
    if (w.party_regrouping()) return false;
    const float old_distance = distance(w.xpos(), w.ypos(), x, y);
    const float next_distance = distance(w.xpos()+dx, w.ypos()+dy, x, y);
    if (w.floor() != floor || next_distance <= 8 * GRID_SIZE || next_distance < old_distance) return true;
    w.set_party_regrouping(true);
    w.set_path_check_counter(0);
    return false;
}
}
