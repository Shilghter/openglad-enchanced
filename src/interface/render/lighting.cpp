/* Copyright (C) 1995-2002  FSGames. Ported by Sean Ford and Yan Shosh
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */
#include <openglad/interface/render/lighting.h>

#include <openglad/core/constants.h>
#include <openglad/core/decordefs.h>
#include <openglad/core/light_field.h>
#include <openglad/core/order.h>
#include <openglad/core/pixdefs.h>
#include <openglad/core/test_trace.h>
#include <openglad/gameplay/game_world.h>
#include <openglad/gameplay/pixie_data.h>
#include <openglad/gameplay/walker.h>
#include <openglad/interface/render/effects.h>
#include <openglad/interface/render/pal32.h>
#include <openglad/interface/render/view.h>
#include <openglad/interface/render/walker_draw.h>
#include <openglad/interface/screen.h>
#include <openglad/interface/session_state.h>
#include <openglad/resources/gparser.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace og::lighting {

namespace {

// Palette-band colours the lights borrow: fire is the ORANGE cycled band's
// warm glow, lightning/flash a cold blue-white, magic a violet.
constexpr LightDef kLava{30.0f, 0.34f, 0.19f, 0.07f, 0.0f};
constexpr LightDef kTorch{52.0f, 0.80f, 0.52f, 0.25f, 0.0f};
constexpr LightDef kBrazier{60.0f, 0.95f, 0.62f, 0.30f, 0.0f};

constexpr LightDef kFireball{44.0f, 0.95f, 0.58f, 0.25f, 0.42f};
constexpr LightDef kMeteor{56.0f, 1.05f, 0.62f, 0.28f, 0.50f};
constexpr LightDef kFireArrow{28.0f, 0.70f, 0.42f, 0.18f, 0.28f};
constexpr LightDef kLightning{48.0f, 0.75f, 0.85f, 1.05f, 0.48f};
constexpr LightDef kSprinkle{26.0f, 0.38f, 0.48f, 0.60f, 0.26f};
constexpr LightDef kGlow{36.0f, 0.70f, 0.66f, 0.48f, 0.30f};
constexpr LightDef kWave{34.0f, 0.48f, 0.34f, 0.70f, 0.30f};
constexpr LightDef kCircle{32.0f, 0.30f, 0.42f, 0.60f, 0.24f};
constexpr LightDef kExplosion{64.0f, 1.15f, 0.78f, 0.38f, 0.58f};
constexpr LightDef kFlash{44.0f, 0.70f, 0.76f, 0.90f, 0.42f};
constexpr LightDef kMagicShield{30.0f, 0.28f, 0.45f, 0.62f, 0.24f};
constexpr LightDef kExpand{40.0f, 0.50f, 0.38f, 0.72f, 0.30f};
constexpr LightDef kChain{40.0f, 0.62f, 0.70f, 0.90f, 0.42f};
constexpr LightDef kFireElemental{48.0f, 0.85f, 0.50f, 0.22f, 0.34f};
constexpr LightDef kFaerie{30.0f, 0.55f, 0.85f, 0.95f, 0.28f};
constexpr LightDef kGhost{28.0f, 0.42f, 0.52f, 0.82f, 0.20f};

// Magical treasures & pickups: subtle landmarks in dark rooms.
constexpr LightDef kExitPortal{52.0f, 0.55f, 0.72f, 1.00f, 0.42f};
constexpr LightDef kTeleporter{42.0f, 0.58f, 0.42f, 0.95f, 0.38f};
constexpr LightDef kLifeGem{30.0f, 0.45f, 0.90f, 0.55f, 0.34f};
constexpr LightDef kMagicPotion{24.0f, 0.35f, 0.55f, 0.90f, 0.28f};
constexpr LightDef kInvulnPotion{26.0f, 0.95f, 0.82f, 0.35f, 0.30f};
constexpr LightDef kInvisPotion{22.0f, 0.65f, 0.75f, 0.90f, 0.24f};
constexpr LightDef kFlightPotion{24.0f, 0.40f, 0.85f, 0.95f, 0.28f};
constexpr LightDef kSpeedPotion{24.0f, 0.95f, 0.88f, 0.30f, 0.28f};

// Arcane / necromantic generators.
constexpr LightDef kTowerGen{44.0f, 0.50f, 0.42f, 0.82f, 0.35f};
constexpr LightDef kBonesGen{34.0f, 0.35f, 0.70f, 0.65f, 0.25f};

// Dynamic buff auras on living units.
constexpr LightDef kInvulnAura{30.0f, 0.88f, 0.76f, 0.34f, 0.30f};
constexpr LightDef kSpeedAura{24.0f, 0.55f, 0.85f, 0.88f, 0.22f};

// Lights may sit off-screen and still reach it: scan this many tiles past
// each viewport edge (the largest tile light radius, rounded up).
constexpr int kTileMargin = 4;

// Gentle per-source flame flicker, a pure function of (tick, position): two
// incommensurate sines, so neighbouring torches never pulse in lockstep.
float flicker(std::uint32_t tick, int i, int j)
{
    const float t = static_cast<float>(tick);
    const float ph = static_cast<float>(i * 7 + j * 13);
    return 0.90f + 0.06f * std::sin(t * 0.21f + ph) +
           0.04f * std::sin(t * 0.53f + ph * 1.7f);
}

// Deterministic per-entity modulation: brisk flame flicker for fire/explosions,
// calmer breathing pulse for arcane spells, portals, potions, and generators.
float entity_pulse(std::uint32_t tick, std::uint32_t entity_id, bool is_fire)
{
    const float t = static_cast<float>(tick);
    const float ph = static_cast<float>((entity_id * 2654435761u) & 0xFFu) * 0.025f;
    if (is_fire)
        return 0.94f + 0.06f * std::sin(t * 0.24f + ph) +
               0.04f * std::sin(t * 0.59f + ph * 1.3f);
    return 0.96f + 0.04f * std::sin(t * 0.14f + ph);
}

bool is_fire_entity(Order order, int family) noexcept
{
    if (order == Order::Living)
        return family == FAMILY_FIREELEMENTAL;
    if (order == Order::Weapon)
        return family == FAMILY_FIREBALL || family == FAMILY_METEOR ||
               family == FAMILY_FIRE_ARROW;
    if (order == Order::FX)
        return family == FAMILY_EXPLOSION;
    return false;
}

og::light::RgbColor biome_ambient_color(og::light::LightingLevel level,
                                        SceneBiome biome,
                                        bool frozen_palette,
                                        int lightning_intensity) noexcept
{
    const bool outdoor = biome != SceneBiome::Dungeon;
    const float base = std::min(
        1.0f, og::light::ambient_for_level(level) +
                  (outdoor ? og::light::kOutdoorAmbientBonus : 0.0f));
    og::light::RgbColor tint{1.0f, 1.0f, 1.0f};
    if (frozen_palette)
        tint = {0.84f, 0.94f, 1.00f};
    else
    {
        switch (biome)
        {
        case SceneBiome::Dungeon:
            tint = {0.88f, 0.92f, 1.00f};
            break;
        case SceneBiome::Snow:
            tint = {0.92f, 0.96f, 1.00f};
            break;
        case SceneBiome::Volcanic:
            tint = {1.00f, 0.91f, 0.85f};
            break;
        case SceneBiome::Forest:
            tint = {0.92f, 1.00f, 0.94f};
            break;
        case SceneBiome::Outdoor:
            tint = {1.00f, 0.99f, 0.96f};
            break;
        }
    }
    og::light::RgbColor amb{
        std::min(1.0f, base * tint.r),
        std::min(1.0f, base * tint.g),
        std::min(1.0f, base * tint.b),
    };
    if (lightning_intensity > 0)
    {
        // Peak storm flash lifts ambient almost to full cool white; afterglow
        // holds half of that boost.
        const float k = lightning_intensity >= 2 ? 0.90f : 0.45f;
        amb.r = std::min(1.0f, amb.r + (0.96f - amb.r) * k);
        amb.g = std::min(1.0f, amb.g + (0.99f - amb.g) * k);
        amb.b = std::min(1.0f, amb.b + (1.00f - amb.b) * k);
    }
    return amb;
}

float vignette_for_level(og::light::LightingLevel level, int numviews) noexcept
{
    if (numviews >= 3)
        return 0.0f;
    float strength = 0.0f;
    switch (level)
    {
    case og::light::LightingLevel::Dim:
        strength = 0.16f;
        break;
    case og::light::LightingLevel::Normal:
        strength = 0.13f;
        break;
    case og::light::LightingLevel::Bright:
        strength = 0.09f;
        break;
    case og::light::LightingLevel::Off:
        return 0.0f;
    }
    return numviews == 2 ? strength * 0.5f : strength;
}

bool tile_casts_contact_ao(int tile, int decor) noexcept
{
    if (tile_blocks_light(tile))
        return true;
    switch (tile)
    {
    case PIX_WALL_ARROW_GRASS:
    case PIX_WALL_ARROW_FLOOR:
    case PIX_WALL_ARROW_GRASS_DARK:
    case PIX_COLUMN1:
    case PIX_COLUMN2:
    case PIX_BOULDER_1:
    case PIX_BOULDER_2:
    case PIX_BOULDER_3:
    case PIX_BOULDER_4:
    case PIX_TREE_B1:
    case PIX_TREE_M1:
    case PIX_TREE_ML:
    case PIX_TREE_T1:
    case PIX_TREE_MR:
    case PIX_TREE_MT:
    case PIX_CLIFF_BOTTOM:
    case PIX_CLIFF_LEFT:
    case PIX_CLIFF_RIGHT:
        return true;
    default:
        break;
    }
    switch (decor)
    {
    case DECOR_BOULDER_1:
    case DECOR_BOULDER_2:
    case DECOR_BOULDER_3:
    case DECOR_BOULDER_4:
    case DECOR_COLUMN_BOTTOM:
    case DECOR_COLUMN_TOP:
        return true;
    default:
        return false;
    }
}

bool tile_receives_contact_ao(int tile, int decor) noexcept
{
    if (tile_casts_contact_ao(tile, decor))
        return false;
    switch (tile)
    {
    case PIX_AIR:
    case PIX_GLASS:
    case PIX_LAVA1:
    case PIX_LAVA2:
    case PIX_VOID1:
        return false;
    default:
        return true;
    }
}

bool tile_is_dark_grass(int tile) noexcept
{
    switch (tile)
    {
    case PIX_GRASS_DARK_1:
    case PIX_GRASS_DARK_2:
    case PIX_GRASS_DARK_3:
    case PIX_GRASS_DARK_4:
    case PIX_GRASS_DARK_LL:
    case PIX_GRASS_DARK_UR:
    case PIX_GRASS_RUBBLE:
    case PIX_GRASS_DARK_B1:
    case PIX_GRASS_DARK_B2:
    case PIX_GRASS_DARK_BR:
    case PIX_GRASS_DARK_R1:
    case PIX_GRASS_DARK_R2:
        return true;
    default:
        return false;
    }
}

inline std::uint32_t scale_rgb_pixel(std::uint32_t p, int mul256) noexcept
{
    const std::uint32_t r = (((p >> 16) & 0xFFu) * static_cast<std::uint32_t>(mul256)) >> 8;
    const std::uint32_t g = (((p >> 8) & 0xFFu) * static_cast<std::uint32_t>(mul256)) >> 8;
    const std::uint32_t b = ((p & 0xFFu) * static_cast<std::uint32_t>(mul256)) >> 8;
    return (p & 0xFF000000u) | (r << 16) | (g << 8) | b;
}

// Per-frame scratch, reused across viewports and frames.
struct Scratch
{
    og::light::LightField light;
    og::light::LightField bloom;
    std::vector<std::uint8_t> emissive;
};

Scratch& scratch()
{
    static Scratch s;
    return s;
}

// The ORANGE cycled band (lava, torch and brazier flames, fireballs) as
// currently mapped, packed 0x00RRGGBB, matching what palette blits wrote.
std::array<std::uint32_t, 8> orange_band_colours()
{
    std::array<std::uint32_t, 8> out{};
    for (int k = 0; k < 8; ++k)
    {
        int r = 0, g = 0, b = 0;
        query_palette_reg(static_cast<unsigned char>(224 + k), &r, &g, &b);
        out[static_cast<std::size_t>(k)] =
            (static_cast<std::uint32_t>(r * 4) << 16) |
            (static_cast<std::uint32_t>(g * 4) << 8) |
            static_cast<std::uint32_t>(b * 4);
    }
    return out;
}

} // namespace

const LightDef* tile_light(int tile) noexcept
{
    switch (tile)
    {
    case PIX_LAVA1:
    case PIX_LAVA2:
        return &kLava;
    case PIX_TORCH1:
    case PIX_TORCH2:
    case PIX_TORCH3:
        return &kTorch;
    case PIX_BRAZIER1:
        return &kBrazier;
    default:
        return nullptr;
    }
}

const LightDef* decor_light(int decor) noexcept
{
    switch (decor)
    {
    case DECOR_TORCH1:
    case DECOR_TORCH2:
    case DECOR_TORCH3:
        return &kTorch;
    case DECOR_BRAZIER:
        return &kBrazier;
    default:
        return nullptr;
    }
}

bool tile_blocks_light(int tile) noexcept
{
    switch (tile)
    {
    case PIX_H_WALL1:
    case PIX_WALL2:
    case PIX_WALL3:
    case PIX_WALL4:
    case PIX_WALL5:
    case PIX_WALL_LL:
    case PIX_WALLSIDE1:
    case PIX_WALLSIDE_L:
    case PIX_WALLSIDE_R:
    case PIX_WALLSIDE_C:
    case PIX_WALLSIDE_CRACK_C1:
    case PIX_WALLTOP_H:
    case PIX_CLIFF_TOP:
    case PIX_CLIFF_TOP_L:
    case PIX_CLIFF_TOP_R:
    case PIX_CLIFF_BACK_1:
    case PIX_CLIFF_BACK_2:
    case PIX_CLIFF_BACK_L:
    case PIX_CLIFF_BACK_R:
        return true;
    default:
        return false;
    }
}

const LightDef* walker_light(Order order, int family) noexcept
{
    switch (order)
    {
    case Order::Weapon:
        switch (family)
        {
        case FAMILY_FIREBALL: return &kFireball;
        case FAMILY_METEOR: return &kMeteor;
        case FAMILY_FIRE_ARROW: return &kFireArrow;
        case FAMILY_LIGHTNING: return &kLightning;
        case FAMILY_SPRINKLE: return &kSprinkle;
        case FAMILY_GLOW: return &kGlow;
        case FAMILY_WAVE:
        case FAMILY_WAVE2:
        case FAMILY_WAVE3: return &kWave;
        case FAMILY_CIRCLE_PROTECTION: return &kCircle;
        default: return nullptr;
        }
    case Order::FX:
        switch (family)
        {
        case FAMILY_EXPLOSION: return &kExplosion;
        case FAMILY_FLASH: return &kFlash;
        case FAMILY_MAGIC_SHIELD: return &kMagicShield;
        case FAMILY_EXPAND: return &kExpand;
        case FAMILY_CHAIN: return &kChain;
        default: return nullptr;
        }
    case Order::Living:
        switch (family)
        {
        case FAMILY_FIREELEMENTAL: return &kFireElemental;
        case FAMILY_FAERIE: return &kFaerie;
        case FAMILY_GHOST: return &kGhost;
        default: return nullptr;
        }
    case Order::Treasure:
        switch (family)
        {
        case FAMILY_MAGIC_POTION: return &kMagicPotion;
        case FAMILY_INVIS_POTION: return &kInvisPotion;
        case FAMILY_INVULNERABLE_POTION: return &kInvulnPotion;
        case FAMILY_FLIGHT_POTION: return &kFlightPotion;
        case FAMILY_SPEED_POTION: return &kSpeedPotion;
        case FAMILY_EXIT: return &kExitPortal;
        case FAMILY_TELEPORTER: return &kTeleporter;
        case FAMILY_LIFE_GEM: return &kLifeGem;
        default: return nullptr;
        }
    case Order::Generator:
        switch (family)
        {
        case FAMILY_TOWER: return &kTowerGen;
        case FAMILY_BONES: return &kBonesGen;
        default: return nullptr;
        }
    default:
        return nullptr;
    }
}

bool draw_tile_contact_shadows(viewscreen* vs, GameWorld& world)
{
    if (vs == nullptr || vs->editor_authoring_view_ || vs->camera_view_)
        return false;
    if (!cfg.is_on("effects", "shadows"))
        return false;
    const og::light::LightingLevel level = og::light::parse_lighting_level(
        cfg.get_setting("effects", "lighting"));
    if (level == og::light::LightingLevel::Off)
        return false;

    screen* scr = og::runtime::current_session != nullptr
        ? og::runtime::current_session->myscreen_ : nullptr;
    CanvasRgbView canvas;
    if (scr == nullptr || !scr->active_canvas_rgb(canvas))
        return false;

    const int floor = static_cast<int>(vs->current_floor_);
    const PixieData& grid = world.grid_for_floor(floor);
    if (!grid.valid())
        return false;
    const PixieData& decor = world.decor_for_floor(floor);
    const bool has_decor = decor.valid() && decor.w == grid.w && decor.h == grid.h;

    const int x0 = std::max(0, static_cast<int>(vs->xloc));
    const int y0 = std::max(0, static_cast<int>(vs->yloc));
    const int x1 = std::min(canvas.w, static_cast<int>(vs->endx));
    const int y1 = std::min(canvas.h, static_cast<int>(vs->endy));
    if (x0 >= x1 || y0 >= y1)
        return false;

    const int gw = static_cast<int>(grid.w);
    const int gh = static_cast<int>(grid.h);
    const int i0 = std::max(0, static_cast<int>(vs->topx) / GRID_SIZE - 1);
    const int j0 = std::max(0, static_cast<int>(vs->topy) / GRID_SIZE - 1);
    const int i1 = std::min(gw - 1, static_cast<int>(vs->topx + (x1 - x0)) / GRID_SIZE + 1);
    const int j1 = std::min(gh - 1, static_cast<int>(vs->topy + (y1 - y0)) / GRID_SIZE + 1);

    const auto cell_casts = [&](int gx, int gy) noexcept -> bool {
        if (gx < 0 || gy < 0 || gx >= gw || gy >= gh)
            return false;
        const std::size_t idx = static_cast<std::size_t>(gx + gw * gy);
        const int t = static_cast<int>(grid.data[idx]);
        const int d = has_decor ? static_cast<int>(decor.data[idx]) : 0;
        return tile_casts_contact_ao(t, d);
    };

    // Scale AO subtly with lighting level (Dim deeper, Bright lighter).
    const int level_scale = level == og::light::LightingLevel::Dim ? 280
        : (level == og::light::LightingLevel::Bright ? 215 : 256);

    // Base darkening fractions (out of 256: 72 = 28% darker) for NW sun.
    static constexpr int kNorthDark[5] = {72, 56, 40, 24, 12};
    static constexpr int kWestDark[4]  = {62, 44, 26, 12};
    static constexpr int kCreaseDark[2] = {30, 14};

    int shaded_tiles = 0;
    for (int j = j0; j <= j1; ++j)
    {
        for (int i = i0; i <= i1; ++i)
        {
            const std::size_t cell = static_cast<std::size_t>(i + gw * j);
            const int tile = static_cast<int>(grid.data[cell]);
            const int dec = has_decor ? static_cast<int>(decor.data[cell]) : 0;
            if (!tile_receives_contact_ao(tile, dec))
                continue;

            const bool n = cell_casts(i, j - 1);
            const bool w = cell_casts(i - 1, j);
            const bool s = cell_casts(i, j + 1);
            const bool e = cell_casts(i + 1, j);
            const bool nw = !n && !w && cell_casts(i - 1, j - 1);
            if (!n && !w && !s && !e && !nw)
                continue;

            const int tx = i * GRID_SIZE - static_cast<int>(vs->topx) + static_cast<int>(vs->xloc);
            const int ty = j * GRID_SIZE - static_cast<int>(vs->topy) + static_cast<int>(vs->yloc);
            const int px0 = std::max(tx, x0);
            const int py0 = std::max(ty, y0);
            const int px1 = std::min(tx + GRID_SIZE, x1);
            const int py1 = std::min(ty + GRID_SIZE, y1);
            if (px0 >= px1 || py0 >= py1)
                continue;

            const int tile_scale = tile_is_dark_grass(tile) ? level_scale / 2 : level_scale;
            for (int py = py0; py < py1; ++py)
            {
                const int ly = py - ty;
                std::uint32_t* row =
                    canvas.pixels + static_cast<std::ptrdiff_t>(py) * canvas.pitch_px;
                const int dn = (n && ly < 5) ? kNorthDark[ly] : 0;
                const int ds = (s && ly >= GRID_SIZE - 2) ? kCreaseDark[GRID_SIZE - 1 - ly] : 0;
                for (int px = px0; px < px1; ++px)
                {
                    const int lx = px - tx;
                    int dark = std::max(dn, ds);
                    if (w && lx < 4)
                        dark = std::max(dark, kWestDark[lx]);
                    if (e && lx >= GRID_SIZE - 2)
                        dark = std::max(dark, kCreaseDark[GRID_SIZE - 1 - lx]);
                    if (nw && lx < 3 && ly < 3)
                    {
                        const int dist = lx + ly;
                        if (dist < 4)
                            dark = std::max(dark, 46 - dist * 11);
                    }
                    if (dark <= 0)
                        continue;
                    const int scaled = std::min(110, (dark * tile_scale) >> 8);
                    row[px] = scale_rgb_pixel(row[px], 256 - scaled);
                }
            }
            ++shaded_tiles;
        }
    }
    if (shaded_tiles > 0)
        TRACE("effects", "contact_ao floor=%d tiles=%d", floor, shaded_tiles);
    return shaded_tiles > 0;
}

bool draw_scene_lighting(viewscreen* vs, GameWorld& world)
{
    if (vs == nullptr || vs->editor_authoring_view_ || vs->camera_view_)
        return false;
    const og::light::LightingLevel level = og::light::parse_lighting_level(
        cfg.get_setting("effects", "lighting"));
    const bool lighting_on = level != og::light::LightingLevel::Off;
    const bool bloom_on = cfg.is_on("effects", "bloom");
    if (!lighting_on && !bloom_on)
        return false;

    screen* scr = og::runtime::current_session != nullptr
        ? og::runtime::current_session->myscreen_ : nullptr;
    CanvasRgbView canvas;
    if (scr == nullptr || !scr->active_canvas_rgb(canvas))
        return false;

    // The viewport rect, clipped to the canvas (endx/endy are exclusive).
    const int x0 = std::max(0, static_cast<int>(vs->xloc));
    const int y0 = std::max(0, static_cast<int>(vs->yloc));
    const int x1 = std::min(canvas.w, static_cast<int>(vs->endx));
    const int y1 = std::min(canvas.h, static_cast<int>(vs->endy));
    const int w = x1 - x0;
    const int h = y1 - y0;
    if (w <= 0 || h <= 0)
        return false;
    std::uint32_t* const pixels =
        canvas.pixels + static_cast<std::ptrdiff_t>(y0) * canvas.pitch_px + x0;

    Scratch& s = scratch();
    s.light.reset(w, h);
    s.bloom.reset(w, h);
    s.emissive.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), 0);

    const int floor = static_cast<int>(vs->current_floor_);
    const bool multifloor = world.floor_count() > 1;
    const std::uint32_t tick = effects_frame_tick();
    // Rect-local position of a canvas point.
    const auto local_x = [&](int canvas_x) { return static_cast<float>(canvas_x - x0); };
    const auto local_y = [&](int canvas_y) { return static_cast<float>(canvas_y - y0); };
    int lights = 0;

    // --- Wall blockers + map lights: lava, torch, brazier -------------------
    const PixieData& grid = world.grid_for_floor(floor);
    const PixieData& decor = world.decor_for_floor(floor);
    const bool has_decor = decor.valid() && decor.w == grid.w && decor.h == grid.h;
    if (grid.valid())
    {
        const int gw = static_cast<int>(grid.w);
        const int gh = static_cast<int>(grid.h);
        const int i0 = std::max(0, static_cast<int>(vs->topx) / GRID_SIZE - kTileMargin);
        const int j0 = std::max(0, static_cast<int>(vs->topy) / GRID_SIZE - kTileMargin);
        const int i1 = std::min(gw - 1, static_cast<int>(vs->topx + (x1 - x0)) / GRID_SIZE + kTileMargin);
        const int j1 = std::min(gh - 1, static_cast<int>(vs->topy + (y1 - y0)) / GRID_SIZE + kTileMargin);

        // Pass 1: rasterize solid wall/cliff tiles into the quarter-res
        // light-blocker mask so lights illuminate front wall faces without
        // bleeding through walls into adjacent rooms.
        if (lighting_on)
        {
            for (int j = j0; j <= j1; ++j)
                for (int i = i0; i <= i1; ++i)
                {
                    const std::size_t cell = static_cast<std::size_t>(i + gw * j);
                    const int tile = static_cast<int>(grid.data[cell]);
                    if (!tile_blocks_light(tile))
                        continue;
                    const int tx = i * GRID_SIZE - static_cast<int>(vs->topx) + static_cast<int>(vs->xloc) - x0;
                    const int ty = j * GRID_SIZE - static_cast<int>(vs->topy) + static_cast<int>(vs->yloc) - y0;
                    const int cx0 = std::max(0, tx / og::light::kCellPx);
                    const int cy0 = std::max(0, ty / og::light::kCellPx);
                    const int cx1 = std::min(s.light.cells_w() - 1,
                                             (tx + GRID_SIZE - 1) / og::light::kCellPx);
                    const int cy1 = std::min(s.light.cells_h() - 1,
                                             (ty + GRID_SIZE - 1) / og::light::kCellPx);
                    for (int cy = cy0; cy <= cy1; ++cy)
                        for (int cx = cx0; cx <= cx1; ++cx)
                            s.light.set_blocker(cx, cy);
                }
        }

        // Pass 2: splat map tile & decor light sources.
        for (int j = j0; j <= j1; ++j)
            for (int i = i0; i <= i1; ++i)
            {
                const std::size_t cell = static_cast<std::size_t>(i + gw * j);
                const int tile = static_cast<int>(grid.data[cell]);
                const LightDef* def = tile_light(tile);
                if (def == nullptr && has_decor)
                    def = decor_light(static_cast<int>(decor.data[cell]));
                if (def == nullptr)
                    continue;
                // Canvas position of the tile's top-left corner.
                const int tx = i * GRID_SIZE - static_cast<int>(vs->topx) + static_cast<int>(vs->xloc);
                const int ty = j * GRID_SIZE - static_cast<int>(vs->topy) + static_cast<int>(vs->yloc);
                const float f = def == &kLava ? 1.0f : flicker(tick, i, j);
                if (lighting_on)
                    s.light.splat_occluded(local_x(tx + GRID_SIZE / 2), local_y(ty + GRID_SIZE / 2),
                                           def->radius, def->r * f, def->g * f, def->b * f);
                ++lights;
                // A lava tile IS the light: its whole face stays full bright.
                if (def == &kLava)
                    for (int yy = std::max(ty, y0); yy < std::min(ty + GRID_SIZE, y1); ++yy)
                        for (int xx = std::max(tx, x0); xx < std::min(tx + GRID_SIZE, x1); ++xx)
                            s.emissive[static_cast<std::size_t>((yy - y0) * w + (xx - x0))] = 1;
            }
    }

    // --- Entity lights: fire, explosions, spells, treasures, generators -----
    const auto light_list = [&](auto& list)
    {
        for (auto& uptr : list)
        {
            walker* wk = uptr.get();
            if (wk == nullptr || wk->dead() || wk->dormant() || wk->hidden())
                continue;
            if (multifloor && static_cast<int>(wk->floor()) != floor)
                continue;
            const LightDef* def = walker_light(wk->query_order(), wk->family());
            if (def == nullptr && wk->query_order() == Order::Living)
            {
                if (wk->invulnerable_left() > 0)
                    def = &kInvulnAura;
                else if (wk->speed_bonus_left() > 0)
                    def = &kSpeedAura;
            }
            if (def == nullptr)
                continue;
            Sint32 xs = 0, ys = 0;
            ground_plane_anchor(*wk, vs, xs, ys);
            ys -= static_cast<Sint32>(wk->worldz());
            const float cx = local_x(xs + wk->sizex() / 2);
            const float cy = local_y(ys + wk->sizey() / 2);
            if (cx < -def->radius || cy < -def->radius ||
                cx > static_cast<float>(w) + def->radius ||
                cy > static_cast<float>(h) + def->radius)
                continue;
            const float pulse = entity_pulse(
                tick, wk->entity_id(),
                is_fire_entity(wk->query_order(), wk->family()));
            if (lighting_on)
                s.light.splat_occluded(cx, cy, def->radius,
                                       def->r * pulse, def->g * pulse,
                                       def->b * pulse);
            // Spells and magical treasures are often dark or blue, which the
            // colourful-brightness test never picks up: seed their glow explicitly.
            if (bloom_on && def->bloom > 0.0f)
                s.bloom.splat(cx, cy, def->radius * 0.45f,
                              def->r * def->bloom * pulse,
                              def->g * def->bloom * pulse,
                              def->b * def->bloom * pulse);
            ++lights;
        }
    };
    light_list(world.fxlist);
    light_list(world.oblist);
    light_list(world.weaplist);

    // --- Light pass ---------------------------------------------------------
    if (lighting_on)
    {
        // Flame pixels anywhere (torch tips, brazier coals, fireballs drawn in
        // the cycled orange band) are light sources: never darken them.
        const std::array<std::uint32_t, 8> band = orange_band_colours();
        for (int y = 0; y < h; ++y)
        {
            const std::uint32_t* row = pixels + static_cast<std::ptrdiff_t>(y) * canvas.pitch_px;
            for (int x = 0; x < w; ++x)
            {
                const std::uint32_t rgb = row[x] & 0x00FFFFFFu;
                for (const std::uint32_t c : band)
                    if (rgb == c)
                    {
                        s.emissive[static_cast<std::size_t>(y * w + x)] = 1;
                        break;
                    }
            }
        }
        const SceneBiome biome = effects_camera_floor_biome(vs, world);
        const bool frozen = world.current_palette_id == 1;
        const int lightning = effects_weather_lightning_intensity(vs, world);
        const og::light::RgbColor ambient =
            biome_ambient_color(level, biome, frozen, lightning);
        const float vignette = lightning > 0
            ? 0.0f
            : vignette_for_level(level, static_cast<int>(scr->numviews));
        s.light.blur(1, 1);
        og::light::apply_lighting(pixels, canvas.pitch_px, w, h, s.light,
                                  ambient, 1.08f, s.emissive.data(), vignette);
    }

    // --- Bloom pass ---------------------------------------------------------
    if (bloom_on)
    {
        og::light::accumulate_bloom(pixels, canvas.pitch_px, w, h, 0.52f, s.bloom);
        s.bloom.blur(2, 3);
        og::light::add_bloom(pixels, canvas.pitch_px, w, h, s.bloom, 0.72f);
    }

    TRACE("effects", "lighting floor=%d lights=%d light=%d bloom=%d", floor,
          lights, lighting_on ? 1 : 0, bloom_on ? 1 : 0);
    return true;
}

} // namespace og::lighting
