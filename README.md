# Openglad Enchanced

This is a fork of [Openglad](https://github.com/openglad/openglad) in which I build changes that alter gameplay mechanics or looks of the original. 
Original openglad stays true to the original game, adds new campaings, multiplayer and lot of QoL or otherwise features, but the core game stays pretty much as it were. 
I do understand community generally wants Vanilla+ experience, but I wanted to go a little more wild with alterations, hence my fork. 

So far I have built folowign features:


## 1. Graphics Remaster: Sharp Scaling, Scene Lighting & Bloom

A presentation-only visual remaster that preserves the classic look by default and can be toggled off at any time without affecting simulation or gameplay parity.

- **Sharp Pixel Scaling (`Pixels: Sharp` / `Blocky`)**
  - Configurable in **Display Settings** (`graphics.pixel_filter`, defaulting to `sharp`).
  - `Sharp` keeps every game pixel uniform in size on screen and softens only fractional-scale seams (`SDL_SCALEMODE_PIXELART`), eliminating pixel shimmer while scrolling.
  - `Blocky` restores classic plain nearest-neighbor stretching.
- **Dynamic Scene Lighting (`Light: Off / Dim / Normal / Bright`)**
  - Configurable in **Graphics FX** (`effects.lighting`, defaulting to `normal`).
  - Applies biome-tinted ambient lighting (cool slate dungeon shadows, warm volcanic haze, crisp winter snow, mossy forest, and Freeze Time cyan) with a subtle viewport vignette and wall-occluded 2D light rays that illuminate front wall faces without bleeding between rooms.
  - Lit by dynamic colored lights with deterministic flicker/pulse from lava, torches, braziers, fire, explosions, spells (fireballs, lightning, magic shield, chain, and more), magical treasures (exits, teleporters, life gems, potions), arcane/necromantic generators, faeries, ghosts, and buffed heroes, plus cohesive ambient storm lightning flashes.
  - Adds NW-lit floor contact shadows (tile ambient occlusion) around walls, columns, boulders, cliffs, and trees when `effects.shadows` and `effects.lighting` are enabled.
- **Bloom (`Bloom: On / Off`)**
  - Configurable in **Graphics FX** (`effects.bloom`, defaulting to `on`).
  - Adds a soft glow with sub-linear bloom saturation and a filmic highlight roll-off around bright colorful pixels, spells, and light sources so busy fights stay vivid without washing out (automatically superseding the legacy flat `fire_glow` stamp when both lighting and bloom are active).

---

## 2. Solo Campaign Party Orders

Tactical companion management for solo campaign play, allowing Player 1 to direct AI party members without affecting multiplayer or classic parity.

- **Three Party Orders**
  - **Follow** — Companions stay near the active hero and automatically path back (including across stairs/floors) if separated.
  - **Guard** — Places a guard anchor at the hero's current position and floor (marked by a yellow flag on the floor); companions defend around that spot and return to it if pulled away.
  - **Act at will** — Releases companions from follow/guard anchors so they fight and roam freely.
- **HUD & World Feedback**
  - Displays the active order (`ORDER: FOLLOW`, `ORDER: GUARD`, or `ORDER: ACT AT WILL`) in the gameplay HUD.
  - Renders a floor-projected yellow flag marker at the Guard anchor position.
- **Solo Controls & Key Remapping**
  - **4-direction movement defaults (Player 1 solo):** `Space` Attack/Fire, `Z` Guard, `Shifter + Z` Act at will, `X` Follow.
  - **8-direction movement defaults (Player 1 solo):** `K` Guard, `L` Act at will, `J` Follow (Attack keeps its existing binding).
  - All solo party order keys can be viewed and remapped on Player 1's controls screen (Base Camp / `PAUSED` menu) and the `KEYMAP` screen, and are documented in the in-game Help (`F1`) and `web/help.html`.

---

## License

GPL v2 — see [LICENSE](LICENSE).
