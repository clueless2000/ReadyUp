# Ready Up (True Low Ready / High Ready / High Port / Low Port) — v1.1

**Authentic two-layer tactical weapon stances and slung-rifle fixes for Door Kickers 2.**  
Replaces constant full-ADS idle and directional movement with a shoulder-mounted **True Low Ready** (muzzle tilted slightly downward so operators look over the optic for faster PID, snapping up to native full ADS when engaging targets), while applying compressed **High Ready**, **High Port**, **Compressed Low Ready**, or **Low Port (Native)** near obstacles/walls or when *Keep Ready Until Contact* (`L`) is enabled.

## Features
- **Layer 1 — True Low Ready (Non-Aiming):** Shoulder-mounted depressed muzzle across idle, forward/back walk, and left/right strafe for rifles and pistols. Snaps smoothly up to native full ADS while acquiring or firing at shoot targets, preserving walk/strafe leg phase with zero stride stutter.
- **Auto High Ready on Teammates (RGO / FFP Compatible):** Automatically raises to muzzle-up High Ready (or High Port) whenever a standing teammate enters your muzzle lane with clear line-of-sight, and smoothly returns to True Low Ready once clear. Fully compatible with **Rake5000's Realistic Gameplay Overhaul / Friendly Fire Prevention** (zero overlapping hooks; respects over-the-shoulder safe-zone shooting and crouched teammates).
- **Tactical Weapon Cant (`C` / `Shift+C`):** Rolls rifles ~45° inward counter-clockwise while keeping the operator's head upright and level across standing idle, directional walk/strafe, firing, and combined **Canted True Low Ready** (non-aiming `-20°` depressed + `-45°` canted) — with simultaneous raise-and-roll transitions from all 4 Ready stances. Supports Global + per-unit **Off / Auto (NVG/Dark) / Always On** modes with Co-op & Replay sync.
- **Layer 2 — Compressed / Guarded Stances:** High Ready, High Port, Compressed Low Ready, and Low Port (Native), automatically engaged near walls/obstacles or with *Keep Ready Until Contact*.
- **Tactical Sprint & Muzzle Strikes:** One-handed COD-style Tactical Sprint and stance-matched CQB Muzzle Strikes for all stances.
- **Keep Ready Until Contact (`L`):** Keep weapons compressed until contact/Look-At, with configurable *Auto Ready-Up Return Delay* (`0.0–10.0s`, default `1.5s`), 8-o'clock red diamond indicator, and smooth reload chaining.
- **Per-Unit Overrides & In-Game UI (`K`):** Dark tactical emerald-slate in-mission panel for per-trooper stance assignment and live tuning.
- **Slung Weapon & Vest Fixes:** Fixes multi-part slung weapon attachment ordering and automatically normalizes flipped front-center vest `rifle_hang` sockets to a clean left-chest sling.
- **Co-op & Replay Sync:** Silent Co-op sync packets (`\x01HS`) with zero chat spam and full Replay support (including timeline scrubbing).

## Controls
- **Cycle Selected Unit Stance:** `J` (customizable)
- **Cycle Global Stance:** `Shift+J` (customizable)
- **Toggle In-Mission Settings Window:** `K` (customizable)
- **Toggle Keep Ready:** `L` (customizable)

## Load Order & Compatibility
- Place **near the bottom** of your load order (after unit, vest, and weapon mods).
- Do **not** enable alongside **Door kickers 2.1** (which already integrates Ready Up).
- **Requirement:** Door Kickers 2 Modloader (`dk2ml` 2.0.2+).

## Credits
- Built by **clueless2000** using **dk2ml** by **gabrweu**.
