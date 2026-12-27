# Warlord

The computer player TA-COOP seats when a computer is set to **Hard** and no
other brain was chosen for it. Easy and Medium stay the built-in player.

What it does:

- claims metal straight away. An extractor only ever goes on a deposit, one
  cell to the side at most, and nothing else is built on a deposit it could
  still use. On metal worlds extractors go round the base;
- opens with extractor, power, power, factory, power, extractor, since energy is
  what runs out first. The commander then helps the factory with the first
  builders. Rich deposits are claimed before poor ones. Its builders claim no
  more metal while stored energy is under 30%: without power every extractor
  stops. A windmill is judged by the low end of the map's wind;
- once it makes 15 metal a second, builds geothermal plants on the vents on its
  own side, as many as it can use;
- puts up one radar tower ahead of the base;
- picks up the wrecks near its builders when metal is short;
- builds an advanced factory late: at 30 metal a second, with three factories
  and twenty soldiers. Done at half that income it lost most of its matches. The
  advanced builders then replace the richest extractors with better ones;
- opens differently when there is more in store. From 1800 of each resource the
  factory comes first, then power and metal. From 4000 it is factories first,
  with more builders, and power early enough to run them all. Below that the
  economy comes first;
- stands its factories at the back of the base and its guns in front. Where the
  back has no room (the edge of the map, a cliff) they go beside the middle;
- builds no guns until it makes 12 metal a second (8 on Easy), unless it is
  shot at or started rich. Then a front line goes up first, a missile tower and
  a light laser at each of three places ahead of the base. Further guns stand by
  the factories and the outlying extractors. They are paid for out of a small
  share of the metal it makes (8% on Hard) and more where it is shot at;
- keeps a few soldiers home once the first wave has left, walking up and down
  the front line (up to 6 on Hard);
- picks its soldiers by what they are worth in a fight for the metal they cost
  (health, firepower, reach and price), the best the most often. A few watch
  the sky;
- on Medium and Hard, builds an aircraft factory once the economy carries it.
  Its aircraft fly round the base, so that whatever comes is seen early, until
  there are six bombers. Those then go out together, one more each time, at what
  the enemy has least cover over and at what soldiers cannot reach, and come home
  when a third are left. Fighters meet enemy aircraft;
- stops adding buildings when most of the unit limit is used, so that there is
  room for soldiers;
- keeps streets and factory exits clear so its own base never walls it in,
  and puts nothing but extractors where the way through is narrow;
- adds factories whenever metal is piling up, and power to match;
- builds metal converters from spare energy only. When stored energy falls under
  half they all go off; over 90% they come back one at a time;
- builds energy storage when the store keeps filling up, and metal storage once
  it has all the factories it wants;
- sends its first builders to claim metal while the commander builds power;
- checks that a factory's door opens onto clear ground, clears blocked doorways
  and replaces a factory that stays blocked;
- holds new units at a rally point and sends them in waves that grow;
- goes for what shoots before what does not, but only close by;
- gives up on a target its soldiers cannot get at and sends them after another;
  ground units do not chase aircraft;
- keeps its commander near home, and backs it away from the other commander;
- gives its commander its orders back when it is hit. The game clears them each
  time, as 3.1c does, and would leave it standing there under fire;
- lets its commander finish each shot of the D-gun before ordering the next.
  Told to fire twice a second it only ever took aim;
- makes aircraft and hovercraft its whole army when the enemy cannot be walked to.

It reads unit records by what they do, so it plays ARM, CORE and mods alike.
The one exception is the geothermal plant, known by the GEO in its name. It sees the whole map, as the built-in player does.

## Where it comes from

The room (`tools/coop/web/engine-app/serve.py`) gives the page these two
files, and the page puts them in the game's own `Brains/warlord` folder before
the game starts. `Runtime::resolve_brain_seats` then seats it for Hard
computers (`with_hard_brain` in `src/app/brain_seats.cpp`). Choosing another
brain for a seat, or making another brain the default, takes precedence.

## Ideas from other players' AIs

The converter rule (off when energy runs low, on above 90%) and
building converters and storage only from overflow follow the approach of
[KAIK](https://github.com/spring/KAIK), an open-source AI for the Spring engine.
The code here is written from scratch.

Vents, radar, wrecks and the late advanced factory come from Warlord 2.0
(v0.1.28), each tried on its own in matches against the version before. Its map
of dangerous ground was tried too and left out, since it lost more than it won.

## Testing 3.3 against 3.1

This candidate starts from 3.1. Three decisions change on Hard on connected
land maps. Each can be tested separately.

- `expansion` favours short commander trips before the first factory. From
  three to eight extractors, builders favour contested metal on their own
  side when travel costs are close and avoid sites under recent fire.
- `raids` sends two front-line units from the first four or more reserves
  to an exposed outlying extractor. They turn back after 35 seconds or on
  a home alarm. They still count towards the first wave of eight.
- `response` sends up to three nearby reserves to a distant alarm. They stop
  chasing after 25 seconds or 500 map units of pursuit. Home alarms still
  call the whole reserve.

Run `lua5.4 tools/coop/tests/warlord_33.lua` from the repository root for
isolated decisions. For headless games, use a full checkout with the
3.1 commit available. Use a fresh output path for each run.

```sh
mkdir -p /tmp/warlord-baseline
git archive 36c326ec6 brains/warlord | tar -x -C /tmp/warlord-baseline
python3 tools/coop/tests/warlord_matches.py ./build/open-annihilation \
  "/path/to/Total Annihilation" /tmp/warlord-baseline/brains/warlord results-33 \
  --maps "Comet Catcher" "Painted Desert" --seeds 11 23 \
  --variants control expansion raids response all
```

Each map, seed and variant plays four games. Both versions play each
seat as each faction. The control disables all three changes. The example
runs 80 games. Start with one map, one seed and `--variants all` for four.
The CSV reports outcomes from the candidate's perspective and links each
row to a match log. Keep timeouts and draws separate. Compare complete
blocks by map, seat and faction before combining them. Repeat promising
changes with fresh seeds and more maps before promoting the candidate.

## Trying it against the built-in player

```sh
open-annihilation --game-dir <folder> --headless-check \
  --brain-match brains/warlord,builtin --brain-levels hard,hard \
  --brain-map "Painted Desert" --seed 11 --match-ticks 54000
```

Set `DEBUG` to `true` at the top of `brain.lua` for a status line each minute
in `<data-dir>/logs/brains/seat-<n>.log`.
