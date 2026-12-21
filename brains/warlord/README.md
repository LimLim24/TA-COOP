# Warlord

The computer player TA-COOP seats when a computer is set to **Hard** and no
other brain was chosen for it. Easy and Medium stay the built-in player.

What it does:

- claims metal straight away, putting each extractor exactly on its deposit;
- keeps streets and factory exits clear so its own base never walls it in;
- adds factories whenever metal is piling up, and power to match;
- builds metal converters from spare energy only. When stored energy falls under
  60% and is still falling it switches them off, the least efficient first; under
  25% they all go off; over 90% they come back one at a time;
- builds energy storage when the store keeps filling up, and metal storage once
  it has all the factories it wants;
- sends its first builders to claim metal while the commander builds power;
- checks that a factory's door opens onto clear ground, clears blocked doorways
  and replaces a factory that stays blocked;
- holds new units at a rally point and sends them in waves that grow;
- keeps its commander near home, and backs it away from the other commander;
- builds aircraft and hovercraft when the enemy cannot be walked to.

It reads unit records by what they do, never by name, so it plays ARM, CORE
and mods alike. It sees the whole map, as the built-in player does.

## Where it comes from

The room (`tools/coop/web/engine-app/serve.py`) gives the page these two
files, and the page puts them in the game's own `Brains/warlord` folder before
the game starts. `Runtime::resolve_brain_seats` then seats it for Hard
computers (`with_hard_brain` in `src/app/brain_seats.cpp`). Choosing another
brain for a seat, or making another brain the default, takes precedence.

## Ideas from other players' AIs

The converter rule (off below 60%, on above 90%, least efficient off first) and
building converters and storage only from overflow follow the approach of
[KAIK](https://github.com/spring/KAIK), an open-source AI for the Spring engine.
The code here is written from scratch.

## Trying it against the built-in player

```sh
open-annihilation --game-dir <folder> --headless-check \
  --brain-match brains/warlord,builtin --brain-levels hard,hard \
  --brain-map "Painted Desert" --seed 11 --match-ticks 54000
```

Set `DEBUG` to `true` at the top of `brain.lua` for a status line each minute
in `<data-dir>/logs/brains/seat-<n>.log`.
