# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Draw the host's window with the menu art of the player's own game.

The art is read from the archives in the chosen game folder each time the
window opens: a menu background, the title's logo, the menu buttons and the
menu lettering. None of it is kept in this repository or in the package, and
a folder without it leaves the window in its plain look (room_window.py).

Python's standard library alone: the package carries no imaging library.
"""

from pathlib import Path
import struct
import zlib

# What the window is drawn from, by its name inside the game's archives.
BACKGROUND = "bitmaps/createnew.pcx"
TITLE = "bitmaps/frontendx.pcx"
GADGETS = "anims/commongui.gaf"
LETTERING = "anims/hattfont12.gaf"
SMALL_LETTERING = "anims/hattfont11.gaf"
COLOURS = "palettes/palette.pal"

# The menu background is 640 by 480. The window's picture is that, with
# room above for the logo, wider boxes for a long link, and a border.
SOURCE_WIDTH, SOURCE_HEIGHT = 640, 480
ROOM_ABOVE = 70
WIDER_FROM, WIDER_TO = 380, 440  # the columns repeated to widen the boxes
WIDER = 2 * (WIDER_TO - WIDER_FROM)
ROOM_RIGHT = 12
WIDTH = SOURCE_WIDTH + WIDER + ROOM_RIGHT
HEIGHT = SOURCE_HEIGHT + ROOM_ABOVE

# Where the three boxes and the two buttons are in the picture, as
# (left, top, right, bottom), and where each box's label ends.
BOXES = tuple(
    (246, top + ROOM_ABOVE, 482 + WIDER, top + 29 + ROOM_ABOVE)
    for top in (127, 186, 245)
)
BUTTONS = tuple(
    (451 + WIDER, top + ROOM_ABOVE, 571 + WIDER, top + 20 + ROOM_ABOVE)
    for top in (320, 362)
)
LABEL_RIGHT = 232
NOTE_AT = (250, 288 + ROOM_ABOVE)
NOTE_WIDTH = 430
FOOT_AT = (30, HEIGHT - 38)
LAMP_WIDTH = 22  # the light at the right of a button that has one


class Archive:
    """One of the game's archives (HPI, and the UFO, CCX and GP3 of the same form)."""

    def __init__(self, path):
        self.file = open(path, "rb")
        try:
            head = self.file.read(20)
            if len(head) != 20 or head[:4] != b"HAPI":
                raise ValueError("Not a game archive.")
            key, start = struct.unpack("<II", head[12:])
            # Past its first twenty bytes the archive is scrambled by position.
            key = ~((key * 4) | (key >> 6)) & 0xFF if key else None
            self.mask = (
                None
                if key is None
                else bytes(0xFF ^ ((at ^ key) & 0xFF) for at in range(256))
            )
            self.entries = {}
            self._walk(start, "")
        except BaseException:
            self.file.close()
            raise

    def close(self):
        self.file.close()

    def _at(self, offset, length):
        self.file.seek(offset)
        data = self.file.read(length)
        if len(data) != length:
            raise ValueError("The game archive is cut short.")
        if self.mask is None:
            return data
        first = offset % 256
        mask = (self.mask * ((first + length) // 256 + 1))[first : first + length]
        mixed = int.from_bytes(data, "little") ^ int.from_bytes(mask, "little")
        return mixed.to_bytes(length, "little")

    def _name(self, offset):
        name = b""
        while b"\0" not in name:
            name += self._at(offset + len(name), 32)
        return name.split(b"\0")[0].decode("latin-1")

    def _walk(self, offset, folder, depth=0):
        if depth > 16:
            raise ValueError("The game archive's folders nest too deeply.")
        count, table = struct.unpack("<II", self._at(offset, 8))
        if count > 65536:
            raise ValueError("The game archive lists too many files.")
        for index in range(count):
            name_at, data_at, is_folder = struct.unpack(
                "<IIB", self._at(table + index * 9, 9)
            )
            name = folder + self._name(name_at).lower()
            if is_folder:
                self._walk(data_at, name + "/", depth + 1)
            else:
                self.entries[name] = struct.unpack("<IIB", self._at(data_at, 9))

    def read(self, name):
        """The bytes of one file of the archive, by its lower-case path."""
        offset, size, packed = self.entries[name]
        if size > 64 * 1024 * 1024:
            raise ValueError("A file of the game archive is too large.")
        if not packed:
            return self._at(offset, size)
        count = (size + 65535) // 65536
        lengths = struct.unpack(f"<{count}I", self._at(offset, 4 * count))
        at = offset + 4 * count
        out = bytearray()
        for length in lengths:
            marker, _, method, mixed, packed_size, _, _ = struct.unpack(
                "<4sBBBIII", self._at(at, 19)
            )
            if marker != b"SQSH":
                raise ValueError("A file of the game archive is damaged.")
            piece = bytearray(self._at(at + 19, packed_size))
            if mixed:
                for index in range(packed_size):
                    piece[index] = ((piece[index] - index) ^ index) & 0xFF
            out += _unwind(piece) if method == 1 else zlib.decompress(bytes(piece))
            at += length
        return bytes(out[:size])


def _unwind(data):
    """Undo the archive's own packing: bytes, and copies from a 4096-byte window."""
    out = bytearray()
    window = bytearray(4096)
    write = 1
    at = 0
    while True:
        flags = data[at]
        at += 1
        for _ in range(8):
            if not flags & 1:
                byte = data[at]
                at += 1
                out.append(byte)
                window[write] = byte
                write = (write + 1) & 0xFFF
            else:
                word = data[at] | (data[at + 1] << 8)
                at += 2
                read = word >> 4
                if read == 0:
                    return out
                for _ in range((word & 0xF) + 2):
                    byte = window[read]
                    out.append(byte)
                    window[write] = byte
                    read = (read + 1) & 0xFFF
                    write = (write + 1) & 0xFFF
            flags >>= 1


class Picture:
    """A picture as rows of red, green and blue bytes."""

    def __init__(self, width, height, data=None):
        self.width, self.height = width, height
        self.data = bytearray(width * height * 3) if data is None else bytearray(data)

    def row(self, y, left=0, right=None):
        right = self.width if right is None else right
        return self.data[(y * self.width + left) * 3 : (y * self.width + right) * 3]

    def crop(self, left, top, right, bottom):
        out = Picture(right - left, bottom - top)
        for y in range(top, bottom):
            at = (y - top) * out.width * 3
            out.data[at : at + out.width * 3] = self.row(y, left, right)
        return out

    def paste(self, other, left, top):
        """Put another picture on this one, clipped to this one's edges."""
        first = max(0, -left)
        last = min(other.width, self.width - left)
        if last <= first:
            return
        for y in range(max(0, -top), min(other.height, self.height - top)):
            at = ((top + y) * self.width + left + first) * 3
            self.data[at : at + (last - first) * 3] = other.row(y, first, last)

    def mirrored(self):
        out = Picture(self.width, self.height)
        for y in range(self.height):
            row = self.row(y)
            # Reverse the pixels, not the bytes: each pixel is three bytes.
            flipped = bytearray(len(row))
            flipped[0::3] = row[0::3][::-1]
            flipped[1::3] = row[1::3][::-1]
            flipped[2::3] = row[2::3][::-1]
            out.data[y * self.width * 3 : (y + 1) * self.width * 3] = flipped
        return out

    def flipped(self):
        out = Picture(self.width, self.height)
        for y in range(self.height):
            out.data[y * self.width * 3 : (y + 1) * self.width * 3] = self.row(
                self.height - 1 - y
            )
        return out

    def ppm(self):
        """The picture as a binary PPM file, which Tk reads."""
        return b"P6 %d %d 255\n" % (self.width, self.height) + bytes(self.data)


def read_pcx(data):
    """A 256-colour PCX picture as a Picture."""
    left, top, right, bottom = struct.unpack_from("<4H", data, 4)
    planes, stride = data[65], struct.unpack_from("<H", data, 66)[0]
    if data[0] != 10 or data[3] != 8 or planes != 1 or data[-769] != 12:
        raise ValueError("Not a 256-colour PCX picture.")
    width, height = right - left + 1, bottom - top + 1
    if not (0 < width <= 4096 and 0 < height <= 4096 and stride >= width):
        raise ValueError("The PCX picture's size is out of range.")
    colours = data[-768:]
    pixels = bytearray()
    at = 128
    need = stride * height
    while len(pixels) < need:
        byte = data[at]
        at += 1
        if byte >= 0xC0:
            pixels += bytes([data[at]]) * (byte & 0x3F)
            at += 1
        else:
            pixels.append(byte)
    out = Picture(width, height)
    table = [colours[index * 3 : index * 3 + 3] for index in range(256)]
    for y in range(height):
        row = pixels[y * stride : y * stride + width]
        out.data[y * width * 3 : (y + 1) * width * 3] = b"".join(table[p] for p in row)
    return out


def read_gaf(data):
    """The sequences of a GAF file: name -> frames of (width, height, origin x, origin y, clear, pixels)."""
    _, count, _ = struct.unpack_from("<III", data, 0)
    if count > 4096:
        raise ValueError("The GAF file lists too many sequences.")
    sequences = {}
    for entry in struct.unpack_from(f"<{count}I", data, 12):
        frames_count = struct.unpack_from("<H", data, entry)[0]
        name = data[entry + 8 : entry + 40].split(b"\0")[0].decode("latin-1").lower()
        frames = []
        for index in range(frames_count):
            frame = struct.unpack_from("<I", data, entry + 40 + index * 8)[0]
            width, height, x, y, clear, packed, layers, _, pixels_at, _ = (
                struct.unpack_from("<HHhhBBHIII", data, frame)
            )
            if layers or width > 1024 or height > 1024:
                frames.append((0, 0, 0, 0, clear, b""))
                continue
            if not packed:
                pixels = data[pixels_at : pixels_at + width * height]
            else:
                pixels = bytearray([clear]) * (width * height)
                at = pixels_at
                for row in range(height):
                    end = at + 2 + struct.unpack_from("<H", data, at)[0]
                    at += 2
                    x_at = 0
                    while at < end and x_at < width:
                        mask = data[at]
                        at += 1
                        if mask & 1:
                            x_at += mask >> 1
                        elif mask & 2:
                            run = min((mask >> 2) + 1, width - x_at)
                            pixels[row * width + x_at : row * width + x_at + run] = (
                                bytes([data[at]]) * run
                            )
                            at += 1
                            x_at += (mask >> 2) + 1
                        else:
                            run = (mask >> 2) + 1
                            keep = min(run, width - x_at)
                            pixels[row * width + x_at : row * width + x_at + keep] = (
                                data[at : at + keep]
                            )
                            at += run
                            x_at += run
                    at = end
            frames.append((width, height, x, y, clear, bytes(pixels)))
        sequences.setdefault(name, frames)
    return sequences


class Lettering:
    """One of the game's menu fonts: a GAF sequence with a frame for each character."""

    def __init__(self, data, colours):
        self.glyphs = next(iter(read_gaf(data).values()))
        self.colours = colours
        capital = self.glyphs[ord("I")]
        self.height, self.baseline = capital[1], capital[3]

    def _glyph(self, character):
        code = ord(character)
        # A character the font lacks is drawn as its question mark.
        if code >= len(self.glyphs) or (self.glyphs[code][0] == 0 and character != " "):
            code = ord("?")
        return self.glyphs[code]

    def width(self, text, gap=1):
        return sum(self._glyph(c)[0] + gap for c in text) - (gap if text else 0)

    def draw(self, picture, x, y, text, gap=1):
        """Write a text with the top of its capitals at y; returns where it ends."""
        data, stride = picture.data, picture.width
        for character in text:
            width, height, origin_x, origin_y, clear, pixels = self._glyph(character)
            if character != " ":
                for row in range(height):
                    at_y = y + self.baseline - origin_y + row
                    if not 0 <= at_y < picture.height:
                        continue
                    for column in range(width):
                        colour = pixels[row * width + column]
                        at_x = x - origin_x + column
                        if colour != clear and 0 <= at_x < stride:
                            at = (at_y * stride + at_x) * 3
                            data[at : at + 3] = self.colours[colour]
            x += width + gap
        return x

    def fitted(self, text, room, gap=1, keep_end=False):
        """The text, shortened with dots where it is wider than the room it has."""
        if self.width(text, gap) <= room:
            return text
        while text and self.width("..." + text, gap) > room:
            text = text[1:] if keep_end else text[:-1]
        return "..." + text if keep_end else text + "..."

    def wrapped(self, text, room, lines, gap=1):
        """The text broken at spaces into at most this many lines."""
        out, line = [], ""
        for word in text.split():
            longer = f"{line} {word}".strip()
            if line and self.width(longer, gap) > room:
                out.append(line)
                line = word
            else:
                line = longer
        out.append(line)
        if len(out) > lines:
            out = out[:lines]
            out[-1] = self.fitted(out[-1] + " ...", room, gap)
        return [self.fitted(line, room, gap) for line in out]


def _shrunk(picture, width):
    """The picture made smaller, each new pixel the average of those it covers."""
    height = round(width * picture.height / picture.width)
    out = Picture(width, height)
    data, stride = picture.data, picture.width
    for y in range(height):
        top, bottom = y * picture.height // height, max(
            (y + 1) * picture.height // height, 1
        )
        bottom = max(bottom, top + 1)
        for x in range(width):
            left = x * picture.width // width
            right = max((x + 1) * picture.width // width, left + 1)
            red = green = blue = 0
            for row in range(top, bottom):
                piece = data[(row * stride + left) * 3 : (row * stride + right) * 3]
                red += sum(piece[0::3])
                green += sum(piece[1::3])
                blue += sum(piece[2::3])
            count = (bottom - top) * (right - left)
            at = (y * width + x) * 3
            out.data[at : at + 3] = bytes((red // count, green // count, blue // count))
    return out


def _blend(picture, other, left, top, edge):
    """Put another picture on this one, fading it out over its last `edge` pixels."""
    for y in range(other.height):
        for x in range(other.width):
            near = min(x, y, other.width - 1 - x, other.height - 1 - y, edge)
            # Slow at the rim and at full strength, so that no edge shows.
            share = 256 * near * near * (3 * edge - 2 * near) // (edge * edge * edge)
            at = ((top + y) * picture.width + left + x) * 3
            new = other.data[(y * other.width + x) * 3 : (y * other.width + x) * 3 + 3]
            if share >= 256:
                picture.data[at : at + 3] = new
            elif share:
                old = picture.data[at : at + 3]
                picture.data[at : at + 3] = bytes(
                    (n * share + o * (256 - share)) >> 8 for n, o in zip(new, old)
                )


def _background(menu, title):
    """The window's empty picture: the menu's boxes and pipes, the logo, a border."""
    # The menu's own title and labels are painted into it; cover them with
    # plain parts of the same wall.
    menu.paste(menu.crop(96, 6, 372, 44), 96, 46)
    for top in (130, 189, 248):
        menu.paste(menu.crop(96, 160, 234, 180), 96, top)
    elbow = menu.crop(155, 322, 177, 344)
    along = menu.crop(185, 327, 275, 340)
    down = menu.crop(159, 346, 173, 398)

    # Wider boxes: a strip the boxes and the lower pipes cross is repeated,
    # once mirrored so that the wall's pattern meets itself.
    strip = menu.crop(WIDER_FROM, 0, WIDER_TO, SOURCE_HEIGHT)
    wide = Picture(WIDTH, SOURCE_HEIGHT)
    wide.paste(menu.crop(0, 0, WIDER_TO, SOURCE_HEIGHT), 0, 0)
    wide.paste(strip.mirrored(), WIDER_TO, 0)
    wide.paste(strip, WIDER_TO + WIDER // 2, 0)
    wide.paste(menu.crop(WIDER_TO, 0, SOURCE_WIDTH, SOURCE_HEIGHT), WIDER_TO + WIDER, 0)
    edge = menu.crop(SOURCE_WIDTH - ROOM_RIGHT, 0, SOURCE_WIDTH, SOURCE_HEIGHT)
    wide.paste(edge.mirrored(), SOURCE_WIDTH + WIDER, 0)

    out = Picture(WIDTH, HEIGHT)
    above = wide.crop(0, 0, WIDTH, ROOM_ABOVE // 2)
    out.paste(above, 0, 0)
    out.paste(above.flipped(), 0, ROOM_ABOVE // 2)
    out.paste(wide, 0, ROOM_ABOVE)

    # The border: the menu's own pipe along each side, its elbow at each corner.
    inset = 3
    for x in range(inset + elbow.width, WIDTH - inset - elbow.width, along.width):
        piece = along.crop(
            0, 0, min(along.width, WIDTH - inset - elbow.width - x), along.height
        )
        out.paste(piece, x, inset + 5)
        out.paste(piece.flipped(), x, HEIGHT - inset - 5 - along.height)
    for y in range(inset + elbow.height, HEIGHT - inset - elbow.height, down.height):
        piece = down.crop(
            0, 0, down.width, min(down.height, HEIGHT - inset - elbow.height - y)
        )
        out.paste(piece, inset + 4, y)
        out.paste(piece.mirrored(), WIDTH - inset - 4 - down.width, y)
    out.paste(elbow, inset, inset)
    out.paste(elbow.mirrored(), WIDTH - inset - elbow.width, inset)
    out.paste(elbow.flipped(), inset, HEIGHT - inset - elbow.height)
    out.paste(
        elbow.mirrored().flipped(),
        WIDTH - inset - elbow.width,
        HEIGHT - inset - elbow.height,
    )

    logo = _shrunk(title.crop(40, 0, 620, 372), 268)
    _blend(out, logo, (WIDTH - logo.width) // 2, 14, 26)
    return out


class Look:
    """The window's picture, drawn afresh for what it shows."""

    def __init__(self, background, gadgets, lettering, small):
        self.background = background
        self.lettering, self.small = lettering, small
        colours = lettering.colours

        def face(sequence, index):
            width, height, _, _, _, pixels = gadgets[sequence][index]
            if (width, height) != (120, 20):
                raise ValueError("The game's menu buttons are not the size expected.")
            return Picture(width, height, b"".join(colours[p] for p in pixels))

        # A plain button raised, pressed and greyed; a button whose light is
        # red, and one whose light is green.
        self.faces = dict(
            raised=face("buttons0", 8),
            pressed=face("buttons0", 9),
            greyed=face("buttons0", 10),
            red=face("stagebuttn1", 0),
            green=face("stagebuttn1", 1),
        )

    def picture(self, boxes, buttons, note="", foot=""):
        """Draw the window.

        `boxes` is three (label, value, keep_end) and `buttons` two
        (caption, face) with a face of self.faces, or None for no button;
        `note` goes under the boxes and `foot` in the lower left corner.
        """
        out = Picture(WIDTH, HEIGHT, self.background.data)
        for (left, top, right, _), (label, value, keep_end) in zip(BOXES, boxes):
            self.lettering.draw(
                out, LABEL_RIGHT - self.lettering.width(label, 2), top + 8, label, 2
            )
            room = right - left - 20
            font = self.lettering if self.lettering.width(value) <= room else self.small
            font.draw(
                out, left + 10, top + 8, font.fitted(value, room, keep_end=keep_end)
            )
        for (left, top, _, _), button in zip(BUTTONS, buttons):
            if not button:
                continue
            caption, face = button
            out.paste(self.faces[face], left, top)
            lamp = LAMP_WIDTH if face in ("red", "green") else 0
            room = 120 - lamp
            gap = 1 if self.lettering.width(caption, 1) <= room - 12 else 0
            pressed = 1 if face == "pressed" else 0
            self.lettering.draw(
                out,
                left
                + (room - self.lettering.width(caption, gap)) // 2
                + (1 if lamp else 0)
                + pressed,
                top + (20 - self.lettering.height) // 2 + pressed,
                caption,
                gap,
            )
        for index, line in enumerate(self.small.wrapped(note, NOTE_WIDTH, 2)):
            self.small.draw(
                out, NOTE_AT[0], NOTE_AT[1] + index * (self.small.height + 3), line
            )
        self.small.draw(
            out, FOOT_AT[0], FOOT_AT[1], self.small.fitted(foot, NOTE_WIDTH)
        )
        return out


def _archives(folder):
    """The folder's archives: the game's first one first, then its others by name."""
    found = sorted(
        (
            p
            for p in Path(folder).iterdir()
            if p.is_file() and p.suffix.lower() == ".hpi"
        ),
        key=lambda p: (p.name.lower() != "totala1.hpi", p.name.lower()),
    )
    return found


def _files(folder, wanted):
    """These files of the folder's archives, by name, or None where one is missing."""
    files = {}
    for path in _archives(folder):
        archive = Archive(path)
        try:
            for name in wanted:
                if name not in files and name in archive.entries:
                    files[name] = archive.read(name)
        finally:
            archive.close()
        if len(files) == len(wanted):
            return files
    return None


def _colours(data):
    """The game's palette as 256 colours of three bytes."""
    colours = [data[index * 4 : index * 4 + 3] for index in range(256)]
    if len(colours[255]) != 3:
        raise ValueError("The game's palette is cut short.")
    return colours


# Art of another form (a mod's, or a damaged file) is treated as no art.
UNREADABLE = (
    OSError,
    ValueError,
    KeyError,
    IndexError,
    StopIteration,
    struct.error,
    zlib.error,
)


def load(folder):
    """The look drawn from this game folder, or None where the folder lacks its art."""
    try:
        files = _files(
            folder, (BACKGROUND, TITLE, GADGETS, LETTERING, SMALL_LETTERING, COLOURS)
        )
        if files is None:
            return None
        colours = _colours(files[COLOURS])
        menu, title = read_pcx(files[BACKGROUND]), read_pcx(files[TITLE])
        if (menu.width, menu.height) != (SOURCE_WIDTH, SOURCE_HEIGHT) or (
            title.width,
            title.height,
        ) != (SOURCE_WIDTH, SOURCE_HEIGHT):
            return None
        return Look(
            _background(menu, title),
            read_gaf(files[GADGETS]),
            Lettering(files[LETTERING], colours),
            Lettering(files[SMALL_LETTERING], colours),
        )
    except UNREADABLE:
        return None


# The game's page in the browser is drawn over the game's main menu
# (TITLE), 640 by 480: a button in each of its four slots, and the player's
# name in a slot copied from them. These are where, in that picture.
PAGE_SLOTS = ((139, 394), (410, 394), (139, 431), (410, 431))
PAGE_BUTTON = (96, 20)
PAGE_SLOT_FRAME = (
    130,
    387,
    245,
    421,
)  # one slot with its frame, as (left, top, right, bottom)
PAGE_NAME_AT = (263, 409)  # where the copied slot goes


def png(width, height, pixels):
    """A PNG file of red, green, blue and alpha bytes."""

    def chunk(kind, data):
        body = kind + data
        return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body))

    stride = width * 4
    rows = b"".join(
        b"\0" + bytes(pixels[y * stride : (y + 1) * stride]) for y in range(height)
    )
    return (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0))
        + chunk(b"IDAT", zlib.compress(rows, 6))
        + chunk(b"IEND", b"")
    )


def _opaque(picture):
    """A Picture's bytes with full alpha added."""
    out = bytearray(b"\xff") * (picture.width * picture.height * 4)
    out[0::4] = picture.data[0::3]
    out[1::4] = picture.data[1::3]
    out[2::4] = picture.data[2::3]
    return out


def _twice(width, height, cells):
    """A picture twice the size, the steps of its slanted edges rounded.

    `cells` is one value a pixel. Each pixel becomes four; a corner of the
    four takes a neighbour's value where the two neighbours on its sides are
    the same and the other two differ from them (the Scale2x rule, as the
    game itself enlarges lettering).
    """
    out = [0] * (width * height * 4)
    wide = width * 2
    for y in range(height):
        above = (y - 1 if y else y) * width
        below = (y + 1 if y + 1 < height else y) * width
        row = y * width
        for x in range(width):
            here = cells[row + x]
            up = cells[above + x]
            down = cells[below + x]
            left = cells[row + (x - 1 if x else x)]
            right = cells[row + (x + 1 if x + 1 < width else x)]
            at = y * 2 * wide + x * 2
            if up != down and left != right:
                out[at] = left if left == up else here
                out[at + 1] = right if up == right else here
                out[at + wide] = left if left == down else here
                out[at + wide + 1] = right if down == right else here
            else:
                out[at] = out[at + 1] = out[at + wide] = out[at + wide + 1] = here
    return out


def _enlarged(width, height, pixels, times):
    """Bytes of red, green, blue and alpha made 2 or 4 times larger, edges rounded.

    Returns (width, height, bytes) of the larger picture.
    """
    cells = [
        (
            int.from_bytes(pixels[at : at + 4], "little")
            if pixels[at + 3]
            else 0  # one value for every clear pixel, whatever lies under it
        )
        for at in range(0, width * height * 4, 4)
    ]
    while times > 1:
        cells = _twice(width, height, cells)
        width, height, times = width * 2, height * 2, times // 2
    return width, height, b"".join(cell.to_bytes(4, "little") for cell in cells)


# How many times larger the larger pictures of the game's art are that the
# page can be drawn from (src/ui/frontend-renderer/README.md, "A larger
# frame"), and where an archive holds them.
PAGE_LARGER = 4
LARGER_INSIDE = "bitmaps/large/"
# The armour plate among the larger pictures, which fills the page beside the menu.
PLATE = "000000000000be2e.png"


def art_key(kind, width, height, pixels):
    """The name the game gives the larger picture of a piece of its art.

    `kind` is 1 for a picture of red, green and blue and 2 for a sprite of
    those and alpha. The same reckoning as the engine's art_key and art_file,
    without the folder.
    """
    key = 0xCBF29CE484222325
    for byte in bytes([kind]) + struct.pack("<II", width, height) + bytes(pixels):
        key = ((key ^ byte) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return f"{key:016x}.png"


def _larger_pictures(archives, names):
    """The larger pictures of the names asked for, or None unless all are found.

    `archives` are paths of game archives that may hold them; the first that
    holds a name gives it.
    """
    found = {}
    for path in archives:
        try:
            archive = Archive(path)
        except (OSError, ValueError):
            continue
        try:
            for name in names:
                if name not in found and LARGER_INSIDE + name in archive.entries:
                    found[name] = archive.read(LARGER_INSIDE + name)
        except UNREADABLE:
            pass
        finally:
            archive.close()
    return found if len(found) == len(set(names)) else None


def _sheet(lettering, larger=1):
    """A font's characters side by side as a PNG, and where each is in it.

    Returns the PNG and {"height", "baseline", "glyphs"}, glyphs mapping a
    character's code to [left in the sheet, width, height, origin x, origin y],
    all in the font's own pixels. With `larger` 2 or 4 the PNG is that many
    times the size, the steps of the characters' slanted edges rounded.
    """
    glyphs = {}
    # A clear column after each character keeps them apart when enlarged.
    width = sum(glyph[0] + 1 for glyph in lettering.glyphs[32:256] if glyph[0])
    height = max((glyph[1] for glyph in lettering.glyphs[32:256]), default=1) or 1
    pixels = bytearray(max(width, 1) * height * 4)
    left = 0
    for code in range(32, min(256, len(lettering.glyphs))):
        glyph_width, glyph_height, origin_x, origin_y, clear, data = lettering.glyphs[
            code
        ]
        if glyph_width == 0:
            continue
        glyphs[str(code)] = [left, glyph_width, glyph_height, origin_x, origin_y]
        if code != 32:
            for row in range(glyph_height):
                for column in range(glyph_width):
                    colour = data[row * glyph_width + column]
                    if colour != clear:
                        at = (row * width + left + column) * 4
                        pixels[at : at + 3] = lettering.colours[colour]
                        pixels[at + 3] = 255
        left += glyph_width + 1
    if larger > 1:
        width, height, pixels = _enlarged(max(width, 1), height, pixels, larger)
    return png(max(width, 1), height, pixels), dict(
        height=lettering.height, baseline=lettering.baseline, glyphs=glyphs
    )


def page_art(folder, larger=()):
    """The art the game's page in the browser is drawn with, or None where the folder lacks it.

    A dictionary of file name to bytes: menu.png (the main menu), slot.png
    (one framed slot), buttons.png (a button raised, pressed and greyed, one
    under the other), big.png and small.png (the two fonts' characters), and
    look.json, which says where everything goes.

    `larger` are paths of archives that may hold larger pictures of the
    game's art. Where they hold the main menu's and the three button faces',
    the page is drawn PAGE_LARGER times finer: menu.png is the larger menu,
    button0.png, button1.png and button2.png the larger faces (raised,
    pressed, greyed), plate.png the armour beside the menu where they hold
    it (look.json's "plate" says so), the fonts are made larger here, and look.json's
    "scale" says so. slot.png and buttons.png stay as they are, for a page
    that knows no scale.
    """
    import json

    try:
        files = _files(folder, (TITLE, GADGETS, LETTERING, SMALL_LETTERING, COLOURS))
        if files is None:
            return None
        colours = _colours(files[COLOURS])
        menu = read_pcx(files[TITLE])
        if (menu.width, menu.height) != (SOURCE_WIDTH, SOURCE_HEIGHT):
            return None
        faces = read_gaf(files[GADGETS])["buttons0"][12:15]
        width, height = PAGE_BUTTON
        buttons = bytearray()
        for face_width, face_height, _, _, _, pixels in faces:
            if (face_width, face_height) != PAGE_BUTTON:
                return None
            buttons += _opaque(
                Picture(width, height, b"".join(colours[p] for p in pixels))
            )
        if len(buttons) != width * height * 4 * 3:
            return None
        menu_name = art_key(1, menu.width, menu.height, menu.data)
        face_names = [
            art_key(
                2,
                width,
                height,
                buttons[face * width * height * 4 :][: width * height * 4],
            )
            for face in range(3)
        ]
        large = _larger_pictures(larger, [menu_name, *face_names]) if larger else None
        scale = PAGE_LARGER if large else 1
        big, big_places = _sheet(Lettering(files[LETTERING], colours), scale)
        small, small_places = _sheet(Lettering(files[SMALL_LETTERING], colours), scale)
        slot = menu.crop(*PAGE_SLOT_FRAME)
        places = dict(
            scale=scale,
            slot=list(PAGE_SLOT_FRAME),
            width=SOURCE_WIDTH,
            height=SOURCE_HEIGHT,
            slots=[list(slot_at) for slot_at in PAGE_SLOTS],
            button=list(PAGE_BUTTON),
            name=list(PAGE_NAME_AT),
            fonts=dict(big=big_places, small=small_places),
        )
        extra = {}
        if large:
            extra = {f"button{face}.png": large[face_names[face]] for face in range(3)}
            plate = _larger_pictures(larger, [PLATE])
            places["plate"] = plate is not None
            if plate:
                extra["plate.png"] = plate[PLATE]
        return {
            **extra,
            "menu.png": (
                large[menu_name]
                if large
                else png(menu.width, menu.height, _opaque(menu))
            ),
            "slot.png": png(slot.width, slot.height, _opaque(slot)),
            "buttons.png": png(width, height * 3, buttons),
            "big.png": big,
            "small.png": small,
            "look.json": json.dumps(places).encode(),
        }
    except UNREADABLE:
        return None
