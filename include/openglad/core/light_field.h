/* Copyright (C) 1995-2002  FSGames. Ported by Sean Ford and Yan Shosh
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */
#pragma once

// Render-only scene lighting math (the "Remaster" look): a coarse RGB light
// field, the ambient-darkness + light multiply over a canvas rect, and a
// colourful-highlight bloom. Pure and SDL-free: it works on packed XRGB8888
// rows (0x??RRGGBB, the canvas format of every display backend) so the
// kernels are unit-testable headlessly. Nothing here is ever read by the
// simulation; the interface layer decides WHERE the lights are
// (interface/render/lighting.h).

#include <cstdint>
#include <string_view>
#include <vector>

namespace og::light {

// One light-field cell covers kCellPx x kCellPx canvas pixels. Coarse on
// purpose: lights and glow are smooth, and a quarter-resolution grid keeps
// the per-frame cost well under a millisecond on a 356x200 canvas.
inline constexpr int kCellPx = 4;

// cfg effects/lighting: "off" | "dim" | "normal" | "bright". The level is
// the AMBIENT light every unlit pixel keeps (1.0 = classic brightness);
// unknown or empty values read as "normal", the shipped default.
enum class LightingLevel : unsigned char { Off, Dim, Normal, Bright };

LightingLevel parse_lighting_level(std::string_view value) noexcept;
std::string_view lighting_level_value(LightingLevel level) noexcept;
// Off -> Dim -> Normal -> Bright -> Off.
LightingLevel next_lighting_level(LightingLevel level) noexcept;
// Ambient multiplier for a level (Off returns 1.0: no darkening).
float ambient_for_level(LightingLevel level) noexcept;
// Open-sky scenes (the same verdict weather uses) are brighter than halls:
// the outdoor bonus is added to the ambient, capped at 1.0.
inline constexpr float kOutdoorAmbientBonus = 0.12f;

// Linear RGB colour/multiplier used for biome-tinted scene ambient light.
struct RgbColor
{
    float r = 1.0f;
    float g = 1.0f;
    float b = 1.0f;
};

// A coarse RGB accumulation grid over a W x H pixel rect, sampled back at
// pixel resolution with bilinear filtering. Values are linear light, where
// 1.0 restores a pixel to its classic brightness.
class LightField
{
public:
    // Size the grid for a px_w x px_h rect and zero it. Reuses storage.
    void reset(int px_w, int px_h);
    [[nodiscard]] int px_w() const noexcept { return px_w_; }
    [[nodiscard]] int px_h() const noexcept { return px_h_; }
    [[nodiscard]] int cells_w() const noexcept { return cw_; }
    [[nodiscard]] int cells_h() const noexcept { return ch_; }
    [[nodiscard]] bool empty() const noexcept { return !any_; }
    [[nodiscard]] bool has_blockers() const noexcept { return has_blockers_; }

    // Mark a light-field cell as opaque to light rays (solid walls / cliffs).
    // Out-of-range cells are ignored. Cleared on reset().
    void set_blocker(int cx, int cy, std::uint8_t blocked = 1);
    [[nodiscard]] bool blocked(int cx, int cy) const;

    // A soft round light centred at rect pixel (x, y): (1 - d^2/r^2)^2
    // falloff, peak (r, g, b) at the centre, zero at radius_px. Lights
    // partly or wholly outside the rect still light the cells they reach.
    void splat(float x, float y, float radius_px, float r, float g, float b);
    // Wall-occluded splat: identical to splat() when no blockers are set;
    // otherwise marches a coarse grid ray from the light origin to each cell
    // so light illuminates the front face of a wall without bleeding through
    // solid walls into rooms behind them.
    void splat_occluded(float x, float y, float radius_px, float r, float g,
                        float b);
    // Add (r, g, b) to one cell; out-of-range cells are ignored.
    void add_cell(int cx, int cy, float r, float g, float b);
    // Separable box blur, `passes` times (3 passes approximate a gaussian).
    void blur(int radius_cells, int passes);
    // Bilinear sample at rect pixel (x, y) (cell centres sit at
    // (c + 0.5) * kCellPx). Coordinates outside the rect clamp to the edge.
    void sample(int x, int y, float& r, float& g, float& b) const;
    // Raw cell access (tests, diagnostics).
    [[nodiscard]] float cell_r(int cx, int cy) const;
    [[nodiscard]] float cell_g(int cx, int cy) const;
    [[nodiscard]] float cell_b(int cx, int cy) const;

private:
    int px_w_ = 0, px_h_ = 0, cw_ = 0, ch_ = 0;
    bool any_ = false;
    bool has_blockers_ = false;
    std::vector<float> r_, g_, b_, tmp_;
    std::vector<std::uint8_t> blockers_;
};

// Ambient darkness + light: every pixel of the w x h rect starting at
// `pixels` (rows pitch_px Uint32 apart) is multiplied per channel by
// min(cap, ambient + light). A nonzero byte in `emissive` (w*h, row-major,
// may be null) marks a pixel that IS a light source (lava, flame, a spell):
// it keeps its classic colour instead of being darkened.
void apply_lighting(std::uint32_t* pixels, int pitch_px, int w, int h,
                    const LightField& light, float ambient, float cap,
                    const std::uint8_t* emissive);

// Biome-tinted RGB ambient + optional edge vignette (vignette_strength in
// [0, 1], 0 = off). Vignette gently darkens unlit viewport edges while
// sparing emissive pixels and letting nearby dynamic lights cut through.
void apply_lighting(std::uint32_t* pixels, int pitch_px, int w, int h,
                    const LightField& light, RgbColor ambient, float cap,
                    const std::uint8_t* emissive,
                    float vignette_strength = 0.0f);

// Bloom bright pass: each cell accumulates the average over its pixels of
// colour * weight, where weight = max(0, key - threshold) / (1 - threshold)
// and key = max(r,g,b) * min(1, chroma * 2.2). Only bright AND colourful
// pixels glow: white snow, pale stone and HUD-grey stay out of it.
void accumulate_bloom(const std::uint32_t* pixels, int pitch_px, int w, int h,
                      float threshold, LightField& out);

// pixel += bloom * strength (channel-wise, clamped to 255).
void add_bloom(std::uint32_t* pixels, int pitch_px, int w, int h,
               const LightField& bloom, float strength);

} // namespace og::light
