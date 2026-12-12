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

constexpr LightDef kFireball{44.0f, 0.95f, 0.58f, 0.25f, 0.55f};
constexpr LightDef kMeteor{56.0f, 1.05f, 0.62f, 0.28f, 0.65f};
constexpr LightDef kFireArrow{28.0f, 0.70f, 0.42f, 0.18f, 0.35f};
constexpr LightDef kLightning{48.0f, 0.75f, 0.85f, 1.05f, 0.65f};
constexpr LightDef kSprinkle{26.0f, 0.38f, 0.48f, 0.60f, 0.35f};
constexpr LightDef kGlow{36.0f, 0.70f, 0.66f, 0.48f, 0.40f};
constexpr LightDef kWave{34.0f, 0.48f, 0.34f, 0.70f, 0.40f};
constexpr LightDef kCircle{32.0f, 0.30f, 0.42f, 0.60f, 0.30f};
constexpr LightDef kExplosion{64.0f, 1.15f, 0.78f, 0.38f, 0.75f};
constexpr LightDef kFlash{44.0f, 0.70f, 0.76f, 0.90f, 0.55f};
constexpr LightDef kMagicShield{30.0f, 0.28f, 0.45f, 0.62f, 0.30f};
constexpr LightDef kExpand{40.0f, 0.50f, 0.38f, 0.72f, 0.40f};
constexpr LightDef kChain{40.0f, 0.62f, 0.70f, 0.90f, 0.55f};
constexpr LightDef kFireElemental{48.0f, 0.85f, 0.50f, 0.22f, 0.45f};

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
        return family == FAMILY_FIREELEMENTAL ? &kFireElemental : nullptr;
    default:
        return nullptr;
    }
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

    // --- Map lights: lava tiles, torch/brazier tiles and decor ----------------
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
                    s.light.splat(local_x(tx + GRID_SIZE / 2), local_y(ty + GRID_SIZE / 2),
                                  def->radius, def->r * f, def->g * f, def->b * f);
                ++lights;
                // A lava tile IS the light: its whole face stays full bright.
                if (def == &kLava)
                    for (int yy = std::max(ty, y0); yy < std::min(ty + GRID_SIZE, y1); ++yy)
                        for (int xx = std::max(tx, x0); xx < std::min(tx + GRID_SIZE, x1); ++xx)
                            s.emissive[static_cast<std::size_t>((yy - y0) * w + (xx - x0))] = 1;
            }
    }

    // --- Entity lights: fire, explosions and spells ------------------------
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
            if (lighting_on)
                s.light.splat(cx, cy, def->radius, def->r, def->g, def->b);
            // Spells are often dark or blue, which the colourful-brightness
            // test never picks up: seed their glow explicitly.
            if (bloom_on && def->bloom > 0.0f)
                s.bloom.splat(cx, cy, def->radius * 0.45f, def->r * def->bloom,
                              def->g * def->bloom, def->b * def->bloom);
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
        const bool outdoor = effects_camera_floor_reads_outdoor(vs, world);
        const float ambient = std::min(
            1.0f, og::light::ambient_for_level(level) +
                      (outdoor ? og::light::kOutdoorAmbientBonus : 0.0f));
        s.light.blur(1, 1);
        og::light::apply_lighting(pixels, canvas.pitch_px, w, h, s.light,
                                  ambient, 1.08f, s.emissive.data());
    }

    // --- Bloom pass ---------------------------------------------------------
    if (bloom_on)
    {
        og::light::accumulate_bloom(pixels, canvas.pitch_px, w, h, 0.52f, s.bloom);
        s.bloom.blur(2, 3);
        og::light::add_bloom(pixels, canvas.pitch_px, w, h, s.bloom, 1.0f);
    }

    TRACE("effects", "lighting floor=%d lights=%d light=%d bloom=%d", floor,
          lights, lighting_on ? 1 : 0, bloom_on ? 1 : 0);
    return true;
}

} // namespace og::lighting
