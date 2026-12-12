/* Copyright (C) 1995-2002  FSGames. Ported by Sean Ford and Yan Shosh
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */
#pragma once

// Render-only scene lighting ("Remaster" look): an ambient darkening of the
// camera floor, lifted by warm/cold lights at lava, torches, braziers, fire
// and spells, plus a bloom glow on bright colourful pixels and on spells.
// Decides WHERE the lights are; the pixel math lives in core/light_field.h.
// cfg effects/lighting (off|dim|normal|bright) and effects/bloom (on|off)
// gate it; both off touches zero pixels. Never read by the simulation.

#include <openglad/core/constants.h>

class GameWorld;
class viewscreen;

namespace og::lighting {

// One light source kind: radius in canvas pixels, linear RGB peak (1.0
// restores classic brightness at the centre), and how strongly the source
// seeds the bloom (spells are often dark or blue, so the brightness test
// alone would never make them glow).
struct LightDef
{
    float radius = 0.0f;
    float r = 0.0f, g = 0.0f, b = 0.0f;
    float bloom = 0.0f;
};

// Light emitted by a map tile / decor id / entity kind, or nullptr.
const LightDef* tile_light(int tile) noexcept;
const LightDef* decor_light(int decor) noexcept;
const LightDef* walker_light(Order order, int family) noexcept;

// True for solid wall / cliff tiles that occlude dynamic light rays on the
// coarse LightField grid (arrow slits, glass, air, and walkable ground stay
// open).
bool tile_blocks_light(int tile) noexcept;

// Floor contact shadows (tile-based ambient occlusion) cast by solid walls,
// columns, cliffs, boulders, and trees onto adjacent walkable ground on the
// camera floor. Drawn after tiles/decor and before entities; gated on
// effects/shadows == on and effects/lighting != off.
bool draw_tile_contact_shadows(viewscreen* vs, GameWorld& world);

// Light + bloom over vs's viewport on the camera floor of `world`. Called by
// viewscreen::redraw after the floor entities and upper-floor shadows,
// before weather and the gameplay HUD. Returns true when any pixel changed.
bool draw_scene_lighting(viewscreen* vs, GameWorld& world);

} // namespace og::lighting
