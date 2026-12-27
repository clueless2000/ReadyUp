# Ready Up (High Ready / High Port / Low Ready Stances) — v1.0

**Authentic tactical weapon stances and slung-rifle fixes for Door Kickers 2.**  
Adds High Ready, High Port, Low Ready, and Tactical Sprint stances for rifles and pistols, with per-operator overrides, *Keep Ready Until Contact* (`V`), customizable *Auto Ready-Up Return Delay* (`0–10s`), smooth reload chaining, multi-part slung weapon repair, and flipped vest `rifle_hang` normalization.

## Features
- **Tactical Stances:** High Ready, High Port, Low Ready, and Tactical Sprint (custom `.khm` animations for rifles and pistols).
- **Keep Ready Until Contact (`V`):** Keep weapons up until contact clears, with configurable *Auto Ready-Up Return Delay* (`0.0–10.0s`, default `1.5s`) and smooth reload chaining.
- **Per-Unit Overrides & In-Game UI (`/`):** Dark tactical emerald-slate in-mission panel for per-trooper stance assignment and live tuning.
- **Slung Weapon & Vest Fixes:** Fixes multi-part slung weapon attachment ordering (no more weapon parts stranded at boots) and automatically normalizes flipped front-center vest `rifle_hang` sockets (e.g., `FOG_JPC_01/04`, `FCPC_1/2`, `LV119_2`, `PICO_1/3`, `SBS`) to a clean left-chest sling.
- **Co-op & Replay Sync:** Silent Co-op sync packets (`\x01HS`) with zero chat spam and full Replay support.

## Controls
- **Cycle Unit Stance:** `L` (customizable)
- **Toggle Keep Ready:** `V` (customizable)
- **In-Game Settings Window:** `/` (customizable)

## Load Order & Compatibility
- Place **near the bottom** of your load order (after unit, vest, and weapon mods).
- Do **not** enable alongside **Door kickers 2.1** (which already integrates Ready Up).
- **Requirement:** Door Kickers 2 Modloader (`dk2ml` 2.0.2+).

## Credits
- Built by **clueless2000** using **dk2ml** by **gabrweu**.
