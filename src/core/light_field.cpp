/* Copyright (C) 1995-2002  FSGames. Ported by Sean Ford and Yan Shosh
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */
#include <openglad/core/light_field.h>

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace og::light {

namespace {

inline std::size_t at(int cx, int cy, int cw)
{
    return static_cast<std::size_t>(cy) * static_cast<std::size_t>(cw) +
           static_cast<std::size_t>(cx);
}

inline int channel(std::uint32_t p, int shift)
{
    return static_cast<int>((p >> shift) & 0xFFu);
}

inline std::uint32_t clamp_byte(float v)
{
    if (v <= 0.0f)
        return 0u;
    if (v >= 255.0f)
        return 255u;
    return static_cast<std::uint32_t>(v + 0.5f);
}

// Soft filmic shoulder for additive bloom: preserves exact arithmetic below
// 210 and never darkens an already-bright base pixel, while smoothly
// compressing strong additive highlights toward 255 so overlapping spells
// keep their chroma instead of flat-clipping to white.
inline std::uint32_t soft_add_byte(float base, float add)
{
    const float sum = base + add;
    if (sum <= 0.0f)
        return 0u;
    const float knee = std::max(base, 210.0f);
    if (sum <= knee)
        return clamp_byte(sum);
    const float span = 255.0f - knee;
    if (span <= 0.0f)
        return 255u;
    const float excess = sum - knee;
    return clamp_byte(knee + (span * excess) / (span + excess));
}

// Soft-saturate accumulated bloom energy so a lone spell keeps a crisp halo
// while multiple overlapping projectiles/elements cap smoothly instead of
// stacking linearly and washing out the scene.
inline float soft_bloom_energy(float b) noexcept
{
    return b <= 0.0f ? 0.0f : (b / (1.0f + b * 1.45f));
}

// Integer Bresenham line visibility test on the coarse light-field grid.
// Tests strictly intermediate cells between (x0, y0) and (x1, y1), ignoring
// cells within 1 step of the light origin so wall-mounted torches never
// self-occlude, and excluding the destination cell so front wall faces catch
// the light while cells behind the wall remain dark.
bool ray_visible(const std::vector<std::uint8_t>& blockers, int cw, int ch,
                 int x0, int y0, int x1, int y1)
{
    int dx = std::abs(x1 - x0);
    int dy = std::abs(y1 - y0);
    const int sx = x0 < x1 ? 1 : -1;
    const int sy = y0 < y1 ? 1 : -1;
    int err = dx - dy;
    int x = x0;
    int y = y0;
    while (x != x1 || y != y1)
    {
        const int e2 = 2 * err;
        if (e2 > -dy)
        {
            err -= dy;
            x += sx;
        }
        if (e2 < dx)
        {
            err += dx;
            y += sy;
        }
        if (x == x1 && y == y1)
            break;
        if (std::abs(x - x0) <= 1 && std::abs(y - y0) <= 1)
            continue;
        if (x >= 0 && y >= 0 && x < cw && y < ch &&
            blockers[at(x, y, cw)] != 0)
            return false;
    }
    return true;
}

// One separable box pass along a line of `n` values with stride `step`.
void box_line(const float* src, float* dst, int n, std::size_t step, int r)
{
    const float inv = 1.0f / static_cast<float>(2 * r + 1);
    float acc = 0.0f;
    for (int i = -r; i <= r; ++i)
        acc += src[static_cast<std::size_t>(std::clamp(i, 0, n - 1)) * step];
    for (int i = 0; i < n; ++i)
    {
        dst[static_cast<std::size_t>(i) * step] = acc * inv;
        const int add = std::min(n - 1, i + r + 1);
        const int sub = std::max(0, i - r);
        acc += src[static_cast<std::size_t>(add) * step] -
               src[static_cast<std::size_t>(sub) * step];
    }
}

void blur_plane(std::vector<float>& p, std::vector<float>& tmp, int cw, int ch,
                int r)
{
    for (int y = 0; y < ch; ++y)
        box_line(p.data() + at(0, y, cw), tmp.data() + at(0, y, cw), cw, 1, r);
    for (int x = 0; x < cw; ++x)
        box_line(tmp.data() + x, p.data() + x, ch,
                 static_cast<std::size_t>(cw), r);
}

} // namespace

LightingLevel parse_lighting_level(std::string_view value) noexcept
{
    if (value == "off")
        return LightingLevel::Off;
    if (value == "dim")
        return LightingLevel::Dim;
    if (value == "bright")
        return LightingLevel::Bright;
    return LightingLevel::Normal;
}

std::string_view lighting_level_value(LightingLevel level) noexcept
{
    switch (level)
    {
    case LightingLevel::Off:
        return "off";
    case LightingLevel::Dim:
        return "dim";
    case LightingLevel::Bright:
        return "bright";
    case LightingLevel::Normal:
        break;
    }
    return "normal";
}

LightingLevel next_lighting_level(LightingLevel level) noexcept
{
    switch (level)
    {
    case LightingLevel::Off:
        return LightingLevel::Dim;
    case LightingLevel::Dim:
        return LightingLevel::Normal;
    case LightingLevel::Normal:
        return LightingLevel::Bright;
    case LightingLevel::Bright:
        break;
    }
    return LightingLevel::Off;
}

float ambient_for_level(LightingLevel level) noexcept
{
    switch (level)
    {
    case LightingLevel::Dim:
        return 0.58f;
    case LightingLevel::Normal:
        return 0.72f;
    case LightingLevel::Bright:
        return 0.86f;
    case LightingLevel::Off:
        break;
    }
    return 1.0f;
}

void LightField::reset(int px_w, int px_h)
{
    px_w_ = std::max(0, px_w);
    px_h_ = std::max(0, px_h);
    cw_ = (px_w_ + kCellPx - 1) / kCellPx;
    ch_ = (px_h_ + kCellPx - 1) / kCellPx;
    const std::size_t n = static_cast<std::size_t>(cw_) *
                          static_cast<std::size_t>(ch_);
    r_.assign(n, 0.0f);
    g_.assign(n, 0.0f);
    b_.assign(n, 0.0f);
    tmp_.assign(n, 0.0f);
    blockers_.assign(n, 0);
    any_ = false;
    has_blockers_ = false;
}

void LightField::set_blocker(int cx, int cy, std::uint8_t blocked)
{
    if (cx < 0 || cy < 0 || cx >= cw_ || cy >= ch_)
        return;
    blockers_[at(cx, cy, cw_)] = blocked;
    if (blocked != 0)
        has_blockers_ = true;
}

bool LightField::blocked(int cx, int cy) const
{
    if (cx < 0 || cy < 0 || cx >= cw_ || cy >= ch_)
        return false;
    return blockers_[at(cx, cy, cw_)] != 0;
}

void LightField::add_cell(int cx, int cy, float r, float g, float b)
{
    if (cx < 0 || cy < 0 || cx >= cw_ || cy >= ch_)
        return;
    const std::size_t i = at(cx, cy, cw_);
    r_[i] += r;
    g_[i] += g;
    b_[i] += b;
    any_ = true;
}

void LightField::splat(float x, float y, float radius_px, float r, float g,
                       float b)
{
    if (radius_px <= 0.0f || cw_ == 0 || ch_ == 0)
        return;
    const float cell = static_cast<float>(kCellPx);
    const float ccx = x / cell - 0.5f;
    const float ccy = y / cell - 0.5f;
    const float rc = radius_px / cell;
    const float inv_r2 = 1.0f / (rc * rc);
    const int x0 = std::max(0, static_cast<int>(std::floor(ccx - rc)));
    const int x1 = std::min(cw_ - 1, static_cast<int>(std::ceil(ccx + rc)));
    const int y0 = std::max(0, static_cast<int>(std::floor(ccy - rc)));
    const int y1 = std::min(ch_ - 1, static_cast<int>(std::ceil(ccy + rc)));
    for (int cy = y0; cy <= y1; ++cy)
    {
        const float dy = static_cast<float>(cy) - ccy;
        for (int cx = x0; cx <= x1; ++cx)
        {
            const float dx = static_cast<float>(cx) - ccx;
            const float t = 1.0f - (dx * dx + dy * dy) * inv_r2;
            if (t <= 0.0f)
                continue;
            const float f = t * t;
            const std::size_t i = at(cx, cy, cw_);
            r_[i] += r * f;
            g_[i] += g * f;
            b_[i] += b * f;
            any_ = true;
        }
    }
}

void LightField::splat_occluded(float x, float y, float radius_px, float r,
                                float g, float b)
{
    if (!has_blockers_)
    {
        splat(x, y, radius_px, r, g, b);
        return;
    }
    if (radius_px <= 0.0f || cw_ == 0 || ch_ == 0)
        return;
    const float cell = static_cast<float>(kCellPx);
    const float ccx = x / cell - 0.5f;
    const float ccy = y / cell - 0.5f;
    const int lcx = static_cast<int>(std::lround(ccx));
    const int lcy = static_cast<int>(std::lround(ccy));
    const float rc = radius_px / cell;
    const float inv_r2 = 1.0f / (rc * rc);
    const int x0 = std::max(0, static_cast<int>(std::floor(ccx - rc)));
    const int x1 = std::min(cw_ - 1, static_cast<int>(std::ceil(ccx + rc)));
    const int y0 = std::max(0, static_cast<int>(std::floor(ccy - rc)));
    const int y1 = std::min(ch_ - 1, static_cast<int>(std::ceil(ccy + rc)));
    for (int cy = y0; cy <= y1; ++cy)
    {
        const float dy = static_cast<float>(cy) - ccy;
        for (int cx = x0; cx <= x1; ++cx)
        {
            const float dx = static_cast<float>(cx) - ccx;
            const float t = 1.0f - (dx * dx + dy * dy) * inv_r2;
            if (t <= 0.0f)
                continue;
            if (!ray_visible(blockers_, cw_, ch_, lcx, lcy, cx, cy))
                continue;
            const float f = t * t;
            const std::size_t i = at(cx, cy, cw_);
            r_[i] += r * f;
            g_[i] += g * f;
            b_[i] += b * f;
            any_ = true;
        }
    }
}

void LightField::blur(int radius_cells, int passes)
{
    if (radius_cells <= 0 || cw_ == 0 || ch_ == 0 || !any_)
        return;
    for (int p = 0; p < passes; ++p)
    {
        blur_plane(r_, tmp_, cw_, ch_, radius_cells);
        blur_plane(g_, tmp_, cw_, ch_, radius_cells);
        blur_plane(b_, tmp_, cw_, ch_, radius_cells);
    }
}

void LightField::sample(int x, int y, float& r, float& g, float& b) const
{
    r = g = b = 0.0f;
    if (cw_ == 0 || ch_ == 0)
        return;
    const float cell = static_cast<float>(kCellPx);
    const float fx = std::clamp((static_cast<float>(x) + 0.5f) / cell - 0.5f,
                                0.0f, static_cast<float>(cw_ - 1));
    const float fy = std::clamp((static_cast<float>(y) + 0.5f) / cell - 0.5f,
                                0.0f, static_cast<float>(ch_ - 1));
    const int x0 = static_cast<int>(fx);
    const int y0 = static_cast<int>(fy);
    const int x1 = std::min(cw_ - 1, x0 + 1);
    const int y1 = std::min(ch_ - 1, y0 + 1);
    const float tx = fx - static_cast<float>(x0);
    const float ty = fy - static_cast<float>(y0);
    const auto lerp2 = [&](const std::vector<float>& p)
    {
        const float a = p[at(x0, y0, cw_)] * (1.0f - tx) + p[at(x1, y0, cw_)] * tx;
        const float c = p[at(x0, y1, cw_)] * (1.0f - tx) + p[at(x1, y1, cw_)] * tx;
        return a * (1.0f - ty) + c * ty;
    };
    r = lerp2(r_);
    g = lerp2(g_);
    b = lerp2(b_);
}

float LightField::cell_r(int cx, int cy) const { return r_[at(cx, cy, cw_)]; }
float LightField::cell_g(int cx, int cy) const { return g_[at(cx, cy, cw_)]; }
float LightField::cell_b(int cx, int cy) const { return b_[at(cx, cy, cw_)]; }

void apply_lighting(std::uint32_t* pixels, int pitch_px, int w, int h,
                    const LightField& light, float ambient, float cap,
                    const std::uint8_t* emissive)
{
    apply_lighting(pixels, pitch_px, w, h, light,
                   RgbColor{ambient, ambient, ambient}, cap, emissive, 0.0f);
}

void apply_lighting(std::uint32_t* pixels, int pitch_px, int w, int h,
                    const LightField& light, RgbColor ambient, float cap,
                    const std::uint8_t* emissive, float vignette_strength)
{
    if (pixels == nullptr || w <= 0 || h <= 0)
        return;
    const bool lit = !light.empty();
    const float vig = std::clamp(vignette_strength, 0.0f, 0.5f);
    const bool has_vig = vig > 0.001f;
    const float inv_half_w = 2.0f / static_cast<float>(w);
    const float inv_half_h = 2.0f / static_cast<float>(h);
    for (int y = 0; y < h; ++y)
    {
        std::uint32_t* row = pixels + static_cast<std::ptrdiff_t>(y) * pitch_px;
        const std::uint8_t* erow =
            emissive ? emissive + static_cast<std::size_t>(y) *
                                      static_cast<std::size_t>(w)
                     : nullptr;
        const float ny = (static_cast<float>(y) + 0.5f) * inv_half_h - 1.0f;
        const float ny2 = ny * ny;
        for (int x = 0; x < w; ++x)
        {
            if (erow != nullptr && erow[x] != 0)
                continue;
            float lr = 0.0f, lg = 0.0f, lb = 0.0f;
            if (lit)
                light.sample(x, y, lr, lg, lb);
            float v = 1.0f;
            if (has_vig)
            {
                const float nx = (static_cast<float>(x) + 0.5f) * inv_half_w - 1.0f;
                const float r2 = nx * nx + ny2;
                if (r2 > 0.35f)
                {
                    const float t = std::min(1.0f, (r2 - 0.35f) / 1.65f);
                    v = 1.0f - vig * t;
                }
            }
            const float fr = std::min(cap, ambient.r * v + lr);
            const float fg = std::min(cap, ambient.g * v + lg);
            const float fb = std::min(cap, ambient.b * v + lb);
            const std::uint32_t p = row[x];
            row[x] = (p & 0xFF000000u) |
                     (clamp_byte(static_cast<float>(channel(p, 16)) * fr) << 16) |
                     (clamp_byte(static_cast<float>(channel(p, 8)) * fg) << 8) |
                     clamp_byte(static_cast<float>(channel(p, 0)) * fb);
        }
    }
}

void accumulate_bloom(const std::uint32_t* pixels, int pitch_px, int w, int h,
                      float threshold, LightField& out)
{
    if (pixels == nullptr || w <= 0 || h <= 0)
        return;
    threshold = std::clamp(threshold, 0.0f, 0.99f);
    const float norm = 1.0f / (1.0f - threshold);
    const float per_px = 1.0f / static_cast<float>(kCellPx * kCellPx);
    for (int y = 0; y < h; ++y)
    {
        const std::uint32_t* row =
            pixels + static_cast<std::ptrdiff_t>(y) * pitch_px;
        for (int x = 0; x < w; ++x)
        {
            const std::uint32_t p = row[x];
            const float r = static_cast<float>(channel(p, 16)) / 255.0f;
            const float g = static_cast<float>(channel(p, 8)) / 255.0f;
            const float b = static_cast<float>(channel(p, 0)) / 255.0f;
            const float mx = std::max({r, g, b});
            const float mn = std::min({r, g, b});
            const float key = mx * std::min(1.0f, (mx - mn) * 2.2f);
            const float wgt = (key - threshold) * norm;
            if (wgt <= 0.0f)
                continue;
            out.add_cell(x / kCellPx, y / kCellPx, r * wgt * per_px,
                         g * wgt * per_px, b * wgt * per_px);
        }
    }
}

void add_bloom(std::uint32_t* pixels, int pitch_px, int w, int h,
               const LightField& bloom, float strength)
{
    if (pixels == nullptr || w <= 0 || h <= 0 || bloom.empty() ||
        strength <= 0.0f)
        return;
    const float k = strength * 255.0f;
    for (int y = 0; y < h; ++y)
    {
        std::uint32_t* row = pixels + static_cast<std::ptrdiff_t>(y) * pitch_px;
        for (int x = 0; x < w; ++x)
        {
            float br = 0.0f, bg = 0.0f, bb = 0.0f;
            bloom.sample(x, y, br, bg, bb);
            if (br + bg + bb < 0.002f)
                continue;
            const float sr = soft_bloom_energy(br) * k;
            const float sg = soft_bloom_energy(bg) * k;
            const float sb = soft_bloom_energy(bb) * k;
            const std::uint32_t p = row[x];
            row[x] = (p & 0xFF000000u) |
                     (soft_add_byte(static_cast<float>(channel(p, 16)), sr) << 16) |
                     (soft_add_byte(static_cast<float>(channel(p, 8)), sg) << 8) |
                     soft_add_byte(static_cast<float>(channel(p, 0)), sb);
        }
    }
}

} // namespace og::light
