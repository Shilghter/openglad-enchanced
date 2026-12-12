// Scene-lighting math (core/light_field.h): the light field's splat, blur and
// bilinear sample; the ambient + light multiply with emissive exemption; and
// the colourful-only bloom bright pass. Pure, headless.
#include <gtest/gtest.h>

#include <openglad/core/light_field.h>

#include <cstdint>
#include <vector>

namespace {

using og::light::LightField;
using og::light::LightingLevel;

constexpr std::uint32_t rgb(int r, int g, int b)
{
    return (static_cast<std::uint32_t>(r) << 16) |
           (static_cast<std::uint32_t>(g) << 8) | static_cast<std::uint32_t>(b);
}
int red(std::uint32_t p) { return static_cast<int>((p >> 16) & 0xFF); }
int green(std::uint32_t p) { return static_cast<int>((p >> 8) & 0xFF); }
int blue(std::uint32_t p) { return static_cast<int>(p & 0xFF); }

} // namespace

TEST(LightingLevel, parse_cycle_and_ambient)
{
    EXPECT_EQ(LightingLevel::Off, og::light::parse_lighting_level("off"));
    EXPECT_EQ(LightingLevel::Dim, og::light::parse_lighting_level("dim"));
    EXPECT_EQ(LightingLevel::Bright, og::light::parse_lighting_level("bright"));
    EXPECT_EQ(LightingLevel::Normal, og::light::parse_lighting_level("normal"));
    EXPECT_EQ(LightingLevel::Normal, og::light::parse_lighting_level(""));
    EXPECT_EQ(LightingLevel::Normal, og::light::parse_lighting_level("garbage"));

    LightingLevel l = LightingLevel::Off;
    const LightingLevel lap[] = {LightingLevel::Dim, LightingLevel::Normal,
                                 LightingLevel::Bright, LightingLevel::Off};
    for (const LightingLevel expected : lap)
    {
        l = og::light::next_lighting_level(l);
        EXPECT_EQ(expected, l);
        EXPECT_EQ(l, og::light::parse_lighting_level(
                         og::light::lighting_level_value(l)));
    }

    // Off never darkens; brighter levels keep strictly more ambient light.
    EXPECT_FLOAT_EQ(1.0f, og::light::ambient_for_level(LightingLevel::Off));
    EXPECT_LT(og::light::ambient_for_level(LightingLevel::Dim),
              og::light::ambient_for_level(LightingLevel::Normal));
    EXPECT_LT(og::light::ambient_for_level(LightingLevel::Normal),
              og::light::ambient_for_level(LightingLevel::Bright));
    EXPECT_LT(og::light::ambient_for_level(LightingLevel::Bright), 1.0f);
}

TEST(LightField, reset_sizes_the_grid_in_whole_cells)
{
    LightField f;
    f.reset(356, 200);
    EXPECT_EQ(89, f.cells_w());
    EXPECT_EQ(50, f.cells_h());
    EXPECT_TRUE(f.empty());
    f.reset(10, 5); // partial cells round up
    EXPECT_EQ(3, f.cells_w());
    EXPECT_EQ(2, f.cells_h());
}

TEST(LightField, splat_peaks_at_the_centre_and_falls_to_zero_at_the_radius)
{
    LightField f;
    f.reset(64, 64);
    // Centre on cell (8, 8)'s centre: pixel 34, 34 (cells are 4px).
    f.splat(34.0f, 34.0f, 16.0f, 1.0f, 0.5f, 0.25f);
    EXPECT_FALSE(f.empty());
    EXPECT_NEAR(1.0f, f.cell_r(8, 8), 1e-5f);
    EXPECT_NEAR(0.5f, f.cell_g(8, 8), 1e-5f);
    EXPECT_NEAR(0.25f, f.cell_b(8, 8), 1e-5f);
    // Two cells out (8px of a 16px radius): (1 - 0.25)^2 = 0.5625.
    EXPECT_NEAR(0.5625f, f.cell_r(10, 8), 1e-5f);
    EXPECT_GT(f.cell_r(9, 8), f.cell_r(10, 8));
    // At and beyond the radius (4 cells) nothing.
    EXPECT_FLOAT_EQ(0.0f, f.cell_r(12, 8));
    EXPECT_FLOAT_EQ(0.0f, f.cell_r(0, 0));
}

TEST(LightField, splat_outside_the_rect_still_reaches_the_edge)
{
    LightField f;
    f.reset(32, 32);
    f.splat(-6.0f, 16.0f, 20.0f, 1.0f, 1.0f, 1.0f);
    EXPECT_GT(f.cell_r(0, 4), 0.0f) << "an off-screen light lights the edge";
    EXPECT_FLOAT_EQ(0.0f, f.cell_r(7, 4)) << "but not past its radius";
}

TEST(LightField, blur_spreads_light_and_conserves_it_away_from_edges)
{
    LightField f;
    f.reset(64, 64);
    f.add_cell(8, 8, 9.0f, 0.0f, 0.0f);
    f.blur(1, 1);
    // A 3x3 box: the impulse spreads evenly onto its 9 cells.
    EXPECT_NEAR(1.0f, f.cell_r(8, 8), 1e-5f);
    EXPECT_NEAR(1.0f, f.cell_r(7, 9), 1e-5f);
    EXPECT_FLOAT_EQ(0.0f, f.cell_r(10, 8));
    float total = 0.0f;
    for (int y = 0; y < f.cells_h(); ++y)
        for (int x = 0; x < f.cells_w(); ++x)
            total += f.cell_r(x, y);
    EXPECT_NEAR(9.0f, total, 1e-4f);
}

TEST(LightField, sample_is_bilinear_between_cell_centres)
{
    LightField f;
    f.reset(8, 4); // two cells side by side
    f.add_cell(0, 0, 0.0f, 0.0f, 0.0f);
    f.add_cell(1, 0, 1.0f, 0.0f, 0.0f);
    float r = 0, g = 0, b = 0;
    f.sample(1, 1, r, g, b); // left cell's centre region
    EXPECT_NEAR(0.0f, r, 1e-5f);
    f.sample(6, 1, r, g, b); // right cell's centre region
    EXPECT_NEAR(1.0f, r, 1e-5f);
    f.sample(3, 1, r, g, b); // between the centres (1.5 and 5.5)
    EXPECT_GT(r, 0.2f);
    EXPECT_LT(r, 0.8f);
}

TEST(ApplyLighting, ambient_darkens_light_restores_and_emissive_is_exempt)
{
    constexpr int w = 16, h = 4;
    std::vector<std::uint32_t> px(static_cast<std::size_t>(w * h), rgb(200, 100, 50));
    std::vector<std::uint8_t> emissive(px.size(), 0);
    emissive[3] = 1; // pixel (3, 0) is a flame

    LightField light;
    light.reset(w, h);
    // Full light on the right half only.
    for (int cy = 0; cy < light.cells_h(); ++cy)
    {
        light.add_cell(2, cy, 1.0f, 1.0f, 1.0f);
        light.add_cell(3, cy, 1.0f, 1.0f, 1.0f);
    }
    og::light::apply_lighting(px.data(), w, w, h, light, 0.5f, 1.0f, emissive.data());

    EXPECT_EQ(rgb(100, 50, 25), px[0]) << "unlit: ambient halves the colour";
    EXPECT_EQ(rgb(200, 100, 50), px[3]) << "emissive keeps its colour";
    EXPECT_EQ(rgb(200, 100, 50), px[15]) << "lit to the cap: classic colour";
}

TEST(ApplyLighting, cap_bounds_brightening_and_keeps_the_top_byte)
{
    std::uint32_t p = 0xFF000000u | rgb(100, 250, 10);
    LightField light;
    light.reset(4, 4);
    light.add_cell(0, 0, 5.0f, 5.0f, 5.0f);
    og::light::apply_lighting(&p, 1, 1, 1, light, 0.5f, 1.2f, nullptr);
    EXPECT_EQ(0xFF000000u, p & 0xFF000000u);
    EXPECT_EQ(120, red(p));
    EXPECT_EQ(255, green(p)) << "clamped, never wrapped";
    EXPECT_EQ(12, blue(p));
}

TEST(Bloom, only_bright_colourful_pixels_glow)
{
    constexpr int w = 8, h = 4;
    std::vector<std::uint32_t> px(static_cast<std::size_t>(w * h), rgb(40, 40, 40));
    for (int y = 0; y < h; ++y)
    {
        for (int x = 0; x < 4; ++x)
            px[static_cast<std::size_t>(y * w + x)] = rgb(255, 255, 255); // snow
        for (int x = 4; x < 8; ++x)
            px[static_cast<std::size_t>(y * w + x)] = rgb(255, 140, 0); // lava
    }
    LightField bloom;
    bloom.reset(w, h);
    og::light::accumulate_bloom(px.data(), w, w, h, 0.5f, bloom);
    EXPECT_FLOAT_EQ(0.0f, bloom.cell_r(0, 0)) << "white has no chroma: no glow";
    EXPECT_GT(bloom.cell_r(1, 0), 0.5f) << "saturated orange glows";
    EXPECT_GT(bloom.cell_r(1, 0), bloom.cell_b(1, 0)) << "in its own colour";
}

TEST(Bloom, add_bloom_brightens_and_clamps)
{
    std::vector<std::uint32_t> px = {rgb(10, 20, 30), rgb(250, 250, 250)};
    LightField bloom;
    bloom.reset(2, 1);
    bloom.add_cell(0, 0, 0.5f, 0.0f, 0.0f);
    og::light::add_bloom(px.data(), 2, 2, 1, bloom, 1.0f);
    EXPECT_GT(red(px[0]), 10);
    EXPECT_EQ(20, green(px[0]));
    EXPECT_EQ(255, red(px[1])) << "clamped";

    // Zero strength or an empty field touches nothing.
    std::vector<std::uint32_t> keep = {rgb(1, 2, 3)};
    LightField none;
    none.reset(1, 1);
    og::light::add_bloom(keep.data(), 1, 1, 1, none, 1.0f);
    og::light::add_bloom(keep.data(), 1, 1, 1, bloom, 0.0f);
    EXPECT_EQ(rgb(1, 2, 3), keep[0]);
}

TEST(ApplyLighting, rgb_ambient_tints_channels_and_vignette_spares_center_and_emissive)
{
    constexpr int w = 20, h = 20;
    std::vector<std::uint32_t> px(static_cast<std::size_t>(w * h), rgb(200, 200, 200));
    std::vector<std::uint8_t> emissive(px.size(), 0);
    emissive[0] = 1; // top-left corner pixel is emissive

    LightField light;
    light.reset(w, h);
    og::light::apply_lighting(px.data(), w, w, h, light,
                              og::light::RgbColor{0.60f, 0.70f, 0.90f},
                              1.08f, emissive.data(), 0.20f);

    EXPECT_EQ(rgb(200, 200, 200), px[0]) << "emissive corner must not be darkened";
    const std::uint32_t center = px[10 * w + 10];
    const std::uint32_t corner = px[(h - 1) * w + (w - 1)];
    EXPECT_LT(red(center), green(center));
    EXPECT_LT(green(center), blue(center));
    EXPECT_LT(red(corner), red(center)) << "vignette must darken outer corners";
    EXPECT_LT(blue(corner), blue(center));
}

TEST(Bloom, soft_shoulder_compresses_bright_overload_without_darkening_base)
{
    std::vector<std::uint32_t> px = {rgb(200, 120, 40), rgb(240, 240, 240)};
    LightField bloom;
    bloom.reset(2, 1);
    bloom.add_cell(0, 0, 0.40f, 0.20f, 0.0f);
    og::light::add_bloom(px.data(), 2, 2, 1, bloom, 1.0f);
    EXPECT_GT(red(px[0]), 220);
    EXPECT_LT(red(px[0]), 255);
    EXPECT_GT(green(px[0]), 120);
    EXPECT_LT(green(px[0]), 171) << "soft energy roll-off tempers bloom";
    EXPECT_GE(blue(px[1]), 240) << "already-bright unbloomed channel never darkens";

    // Overlapping spells saturate sub-linearly instead of blowing out dark ground.
    std::uint32_t single = rgb(40, 40, 40);
    std::uint32_t stacked = rgb(40, 40, 40);
    LightField one, five;
    one.reset(1, 1);
    five.reset(1, 1);
    one.add_cell(0, 0, 0.5f, 0.0f, 0.0f);
    five.add_cell(0, 0, 2.5f, 0.0f, 0.0f);
    og::light::add_bloom(&single, 1, 1, 1, one, 0.72f);
    og::light::add_bloom(&stacked, 1, 1, 1, five, 0.72f);
    const int delta_one = red(single) - 40;
    const int delta_five = red(stacked) - 40;
    EXPECT_GT(delta_one, 20);
    EXPECT_GT(delta_five, delta_one);
    EXPECT_LT(delta_five, delta_one * 3) << "5x stacked spells must not wash out linearly";
    EXPECT_LT(red(stacked), 180);
}

TEST(LightField, splat_occluded_lights_front_wall_and_blocks_behind_wall)
{
    LightField f;
    f.reset(64, 32); // 16x8 cells
    // Without blockers, splat_occluded falls back to plain splat.
    f.splat_occluded(14.0f, 14.0f, 40.0f, 1.0f, 1.0f, 1.0f);
    EXPECT_GT(f.cell_r(10, 3), 0.0f);

    // Now place a vertical wall at cell column cx = 6.
    f.reset(64, 32);
    for (int cy = 0; cy < f.cells_h(); ++cy)
        f.set_blocker(6, cy);
    EXPECT_TRUE(f.has_blockers());
    EXPECT_TRUE(f.blocked(6, 3));
    EXPECT_FALSE(f.blocked(-1, 3));
    f.set_blocker(-1, 0); // out-of-bounds ignored

    // Light at cell (3, 3) -> pixel (14, 14), radius 40px (10 cells).
    f.splat_occluded(14.0f, 14.0f, 40.0f, 1.0f, 0.8f, 0.6f);
    EXPECT_GT(f.cell_r(4, 3), 0.0f) << "near floor is lit";
    EXPECT_GT(f.cell_r(6, 3), 0.0f) << "front face of wall catches light";
    EXPECT_FLOAT_EQ(0.0f, f.cell_r(8, 3)) << "room behind wall stays dark";

    // Wall-mounted light sitting right on a blocker cell does not self-occlude.
    f.reset(64, 32);
    for (int cx = 0; cx < f.cells_w(); ++cx)
        f.set_blocker(cx, 1);
    f.splat_occluded(30.0f, 6.0f, 32.0f, 1.0f, 0.7f, 0.4f); // on cell (7, 1)
    EXPECT_GT(f.cell_r(7, 4), 0.0f) << "wall torch illuminates room in front";
}
