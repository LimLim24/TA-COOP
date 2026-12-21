# Warlord

The computer player TA-COOP seats when a computer is set to **Hard** and no
other brain was chosen for it. Easy and Medium stay the built-in player.

What it does:

- claims metal straight away, putting each extractor exactly on its deposit;
- keeps streets and factory exits clear so its own base never walls it in;
- adds factories whenever metal is piling up, and power to match;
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

## Trying it against the built-in player

```sh
open-annihilation --game-dir <folder> --headless-check \
  --brain-match brains/warlord,builtin --brain-levels hard,hard \
  --brain-map "Painted Desert" --seed 11 --match-ticks 54000
```

Set `DEBUG` to `true` at the top of `brain.lua` for a status line each minute
in `<data-dir>/logs/brains/seat-<n>.log`.
