# Warlord 2.0

The computer player TA-COOP seats when a computer is set to **Hard** and no
other brain was chosen for it. Easy and Medium stay the built-in player.

What Warlord 2.0 does:

- **Exact metal & geothermal expansion:** places extractors only on the highest-yield
  cell of each deposit (never building over free deposits), claims safe nearby
  Geothermal vents (`game.map:geo_spots()`), and actively reclaims battlefield wrecks
  (`onUnitDestroyed` -> `unit:reclaim()`) for free metal;
- **Real stall recovery & KAIK converter hysteresis:** monitors `energy_spent` vs
  `energy_requested` to recover from stalls immediately, switches metal makers off
  below 60% & falling (all off below 25%), and turns them on above 90%;
- **Deliberate T1 -> T2 tech transition:** caps early T1 factory spam, rushes a T2
  Advanced Lab once the economy can sustain it, assists it with nearby builders,
  immediately builds T2 Constructors, and upgrades existing T1 Mexes to **Moho Metal
  Extractors** while scaling into Fusion Reactors and Moho Metal Makers;
- **Early Radar Towers:** builds radar early so rocket units, artillery, and defenses
  fire at full range;
- **16x16 Ground + Air Threat Map:** tracks enemy static defenses, mobile AA, and army
  clusters to keep builders safe, route fast **raiding packs** around heavy turrets to
  snipe undefended enemy Mexes and Constructors, and guide **bombers/gunships** toward
  low-AA high-value targets;
- **Combined-arms production & air wing:** balances raiders, skirmishers, assault tanks,
  artillery, mobile AA, fighters, and bombers/gunships — adapting dynamically when the
  enemy builds aircraft or heavy static defenses (even on land maps);
- **Strategic late-game weapons:** automatically builds and stockpiles **Anti-Nukes**
  when the enemy builds a nuke silo, and constructs Long-Range Plasma Cannons in
  booming late-game economies;
- **Commander micro & home repair:** D-Guns close threats, retreats from enemy
  Commanders, repairs damaged factories and the Commander, and keeps factory doorways
  and base streets clear.

It reads unit and weapon records purely by their stats, never by unit name, so it plays
ARM, CORE, Core Contingency, and custom mods alike.

## Trying it against the built-in player

```sh
open-annihilation --game-dir <folder> --headless-check \
  --brain-match brains/warlord,builtin --brain-levels hard,hard \
  --brain-map "Painted Desert" --seed 11 --match-ticks 54000
```

Set `DEBUG` to `true` at the top of `brain.lua` for a status line each minute
in `<data-dir>/logs/brains/seat-<n>.log`.
