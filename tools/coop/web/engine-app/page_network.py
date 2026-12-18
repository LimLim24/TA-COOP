# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""A small private network for the browsers playing one game.

A browser has no sockets of the kind the game's network play uses, so the
game built for the browser (src/netgame/socket/web_sockets.cpp) sends what
it would have put on the network through a WebSocket to this relay, which
serve.py answers at /net. Every page that connects is one machine on a
network of their own, 10.77.0.0/24: the relay carries datagrams (to one
address, or to all for the game search) and connections between them, and
nothing reaches or comes from anywhere else.

A message is one binary WebSocket frame: an operation byte, then its fields,
integers big-endian.

    page to relay
    1 UDP_BIND    port(2)
    2 UDP_SEND    to_ip(4) to_port(2) from_port(2) data
    3 LISTEN      port(2)
    4 CONNECT     id(4) to_ip(4) to_port(2) from_port(2)
    5 DATA        id(4) data
    6 CLOSE       id(4)
    9 UNBIND      kind(1: 1 datagram, 3 listening) port(2)
    10 HOSTING    name (UTF-8; empty when the battle room closes)

    relay to page
    0 HELLO       your_ip(4)
    2 UDP         from_ip(4) from_port(2) to_port(2) data
    4 CONNECTED   id(4)
    7 REFUSED     id(4)
    8 ACCEPT      id(4) port(2) peer_ip(4) peer_port(2)
    5 DATA        id(4) data
    6 CLOSE       id(4)

A page numbers the connections it opens below 2^31; the relay numbers those
it hands a listening page from 2^31 up.
"""

from base64 import b64encode
from hashlib import sha1
import struct
import threading

NETWORK = bytes((10, 77, 0))
BROADCASTS = (bytes((255, 255, 255, 255)), NETWORK + bytes((255,)))
LOOPBACK = bytes((127, 0, 0, 1))
MOST_PAGES = 10  # the battle room's seats
LARGEST = 1 << 20


def accept_key(key):
    """The Sec-WebSocket-Accept value for a handshake's key (RFC 6455)."""
    magic = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
    return b64encode(sha1((key + magic).encode()).digest()).decode()


def read_frame(stream):
    """One frame's (opcode, payload) from a client, or None at the end."""
    head = stream.read(2)
    if len(head) < 2:
        return None
    opcode, length = head[0] & 0x0F, head[1] & 0x7F
    if not head[1] & 0x80:  # a client's frames are always masked
        return None
    if length == 126:
        length = struct.unpack(">H", stream.read(2))[0]
    elif length == 127:
        length = struct.unpack(">Q", stream.read(8))[0]
    if length > LARGEST:
        return None
    mask = stream.read(4)
    data = stream.read(length)
    if len(mask) < 4 or len(data) < length:
        return None
    # XOR with the mask repeated, as one big integer: far faster than a loop.
    key = (mask * (length // 4 + 1))[:length]
    plain = (int.from_bytes(data, "big") ^ int.from_bytes(key, "big")).to_bytes(
        length, "big"
    )
    return opcode, plain


def frame(payload, opcode=2):
    """A server's unmasked frame."""
    length = len(payload)
    if length < 126:
        head = bytes((0x80 | opcode, length))
    elif length < 1 << 16:
        head = bytes((0x80 | opcode, 126)) + struct.pack(">H", length)
    else:
        head = bytes((0x80 | opcode, 127)) + struct.pack(">Q", length)
    return head + payload


class Page:
    """One connected page: a machine on the network."""

    def __init__(self, ip, wfile):
        self.ip = ip
        self.wfile = wfile
        self.lock = threading.Lock()
        self.udp = set()
        self.listening = set()
        # This page's connection id -> (the other page, its id for it).
        self.links = {}
        self.next_accepted = 1 << 31
        self.hosting = ""  # the name its battle room is open under

    def send(self, payload):
        try:
            with self.lock:
                self.wfile.write(frame(payload))
                self.wfile.flush()
        except OSError:
            pass


class Relay:
    """The network: the pages on it and what passes between them."""

    def __init__(self):
        self.lock = threading.Lock()
        self.pages = {}

    def join(self, wfile):
        with self.lock:
            for last in range(1, MOST_PAGES + 1):
                ip = NETWORK + bytes((last,))
                if ip not in self.pages:
                    page = self.pages[ip] = Page(ip, wfile)
                    return page
        return None

    def hosting(self):
        """The pages with a battle room open: each one's address and name."""
        with self.lock:
            return [
                {"address": ".".join(map(str, page.ip)), "name": page.hosting}
                for page in self.pages.values()
                if page.hosting
            ]

    def leave(self, page):
        with self.lock:
            self.pages.pop(page.ip, None)
            links, page.links = page.links, {}
        for other, theirs in links.values():
            with self.lock:
                known = other.links.pop(theirs, None)
            if known:
                other.send(b"\x06" + struct.pack(">I", theirs))

    def _target(self, page, ip):
        return page if ip == LOOPBACK else self.pages.get(ip)

    def handle(self, page, message):
        if not message:
            return
        op, body = message[0], message[1:]
        if op == 1 and len(body) == 2:
            page.udp.add(struct.unpack(">H", body)[0])
        elif op == 3 and len(body) == 2:
            page.listening.add(struct.unpack(">H", body)[0])
        elif op == 9 and len(body) == 3:
            ports = page.udp if body[0] == 1 else page.listening
            ports.discard(struct.unpack(">H", body[1:])[0])
        elif op == 10 and len(body) <= 64:
            # The page has opened a battle room under this name; an empty
            # name says it has closed it.
            page.hosting = body.decode("utf-8", "replace")
        elif op == 2 and len(body) >= 8:
            to_ip, (to_port, from_port) = body[:4], struct.unpack(">HH", body[4:8])
            packet = (
                b"\x02" + page.ip + struct.pack(">HH", from_port, to_port) + body[8:]
            )
            with self.lock:
                if to_ip in BROADCASTS:
                    targets = [p for p in self.pages.values() if p is not page]
                else:
                    target = self._target(page, to_ip)
                    targets = [target] if target else []
            for target in targets:
                if to_port in target.udp:
                    target.send(packet)
        elif op == 4 and len(body) == 12:
            mine, to_ip = struct.unpack(">I", body[:4])[0], body[4:8]
            to_port, from_port = struct.unpack(">HH", body[8:12])
            with self.lock:
                target = self._target(page, to_ip)
                ok = (
                    target is not None
                    and to_port in target.listening
                    and mine < 1 << 31
                    and mine not in page.links
                )
                if ok:
                    theirs = target.next_accepted
                    target.next_accepted += 1
                    page.links[mine] = (target, theirs)
                    target.links[theirs] = (page, mine)
            if ok:
                target.send(
                    b"\x08"
                    + struct.pack(">IH", theirs, to_port)
                    + page.ip
                    + struct.pack(">H", from_port)
                )
                page.send(b"\x04" + body[:4])
            else:
                page.send(b"\x07" + body[:4])
        elif op == 5 and len(body) >= 4:
            link = page.links.get(struct.unpack(">I", body[:4])[0])
            if link:
                link[0].send(b"\x05" + struct.pack(">I", link[1]) + body[4:])
        elif op == 6 and len(body) == 4:
            with self.lock:
                link = page.links.pop(struct.unpack(">I", body)[0], None)
                if link:
                    link[0].links.pop(link[1], None)
            if link:
                link[0].send(b"\x06" + struct.pack(">I", link[1]))

    def serve(self, handler):
        """Answer one /net request on an http.server handler until it ends."""
        key = handler.headers.get("Sec-WebSocket-Key")
        if handler.headers.get("Upgrade", "").lower() != "websocket" or not key:
            handler.send_error(400)
            return
        page = self.join(handler.wfile)
        if page is None:
            handler.send_error(503)
            return
        handler.send_response(101)
        handler.send_header("Upgrade", "websocket")
        handler.send_header("Connection", "Upgrade")
        handler.send_header("Sec-WebSocket-Accept", accept_key(key))
        # Not end_headers(): the page's static-file headers do not belong
        # on a handshake, and the hello must not race it.
        with page.lock:
            handler.wfile.write(
                b"".join(handler._headers_buffer) + b"\r\n" + frame(b"\x00" + page.ip)
            )
            handler._headers_buffer = []
            handler.wfile.flush()
        handler.close_connection = True
        try:
            while True:
                got = read_frame(handler.rfile)
                if got is None or got[0] == 8:
                    break
                if got[0] == 9:  # ping
                    with page.lock:
                        handler.wfile.write(frame(got[1], 10))
                        handler.wfile.flush()
                elif got[0] == 2:
                    self.handle(page, got[1])
        except OSError:
            pass
        finally:
            self.leave(page)
