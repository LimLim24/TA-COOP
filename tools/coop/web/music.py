# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Find the player's own music in a selected installation and lay it out as the game disc.

The layout is the engine's CD music (src/audio/README.md, music_disc.cpp):
`music/<n>.<ext>` is disc track n, track 1 is the data track and never plays,
and the playable tracks run from 2 up to the last number with no gap below
it. The kinds are those the CD player gives the game's disc (16 music tracks
after the data track): its tracks 1-7 battle and 8-16 calm, counted from the
first music track, so files 2-8 are battle and 9-17 calm. Every disc gets
these kinds here, whatever its length. The files stay on this computer; the room
serves them only to a signed-in browser of a loopback room (server.py).
"""

from pathlib import Path

# Track 1 of the game disc is data; 2.mp3 is the first music track.
FIRST_AUDIO_TRACK = 2
MAX_TRACKS = 99
# In the order the engine prefers when one number has several files.
EXTENSIONS = (".mp3", ".ogg", ".wav", ".flac")
MIME = {
    ".mp3": "audio/mpeg",
    ".ogg": "audio/ogg",
    ".wav": "audio/wav",
    ".flac": "audio/flac",
}
# The last battle file of the game's disc (its seventh music track); later
# tracks are calm.
LAST_BATTLE_TRACK = 8
# A track file larger than this is not served; the room reads a track whole
# into memory before sending it.
MAX_TRACK_BYTES = 200 * 1024**2


def music_folder(game_dir):
    """The installation's `music` folder, matched without case, or None.

    A folder that is itself a music folder (it holds 2.mp3 or another
    numbered track) is returned as it is, so a player may select either.
    """
    game_dir = Path(game_dir)
    try:
        for entry in sorted(game_dir.iterdir(), key=lambda p: p.name):
            if (
                entry.name.lower() == "music"
                and entry.is_dir()
                and not entry.is_symlink()
            ):
                return entry
    except OSError:
        return None
    return game_dir if scan_disc(game_dir) else None


def track_number(name):
    """The disc track a file name stands for: `<n>.<ext>`, n of one or two digits; 0 otherwise."""
    path = Path(name)
    if path.suffix.lower() not in EXTENSIONS:
        return 0
    stem = path.stem
    if not 1 <= len(stem) <= 2 or not stem.isascii() or not stem.isdigit():
        return 0
    return int(stem)


def track_kind(track):
    """'battle' for files 2-8, 'calm' for the rest, as on the game's disc."""
    return "battle" if track <= LAST_BATTLE_TRACK else "calm"


def scan_disc(directory):
    """The playable tracks of a music folder: {track number: Path}, from 2 with no gap.

    Files are matched by name without case and must be regular files, not
    links. A missing number ends the disc, as on the engine's music disc.
    """
    found = {}
    try:
        entries = sorted(Path(directory).iterdir(), key=lambda p: p.name)
    except OSError:
        return {}
    for entry in entries:
        number = track_number(entry.name)
        if not FIRST_AUDIO_TRACK <= number <= MAX_TRACKS:
            continue
        try:
            if entry.is_symlink() or not entry.is_file():
                continue
        except OSError:
            continue
        rank = EXTENSIONS.index(entry.suffix.lower())
        if number not in found or rank < EXTENSIONS.index(found[number].suffix.lower()):
            found[number] = entry
    disc = {}
    track = FIRST_AUDIO_TRACK
    while track in found:
        disc[track] = found[track]
        track += 1
    return disc


def listing(disc):
    """The JSON the page reads: track numbers, formats and kinds, never paths."""
    return {
        "tracks": [
            {
                "track": track,
                "format": path.suffix.lower()[1:],
                "kind": track_kind(track),
            }
            for track, path in sorted(disc.items())
        ]
    }
