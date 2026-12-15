# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Start a temporary private room with fresh player codes and a folder chooser."""

from hashlib import sha256
from pathlib import Path
import secrets
import webbrowser

import server


def main():
    from tkinter import Tk, filedialog, simpledialog

    root = Tk()
    root.withdraw()
    try:
        folder = filedialog.askdirectory(
            title="Choose the private TA archive folder for both players",
            mustexist=True,
        )
        if not folder:
            return
        origin = simpledialog.askstring(
            "TA-COOP",
            "For a local preview, leave blank and press OK.\n"
            "For two PCs, enter the HTTPS address of your existing Tailscale Serve route to port 8085.",
            parent=root,
        )
        if origin is None:
            return
        origin = origin.strip().rstrip("/")
        local = not origin
        host = guest = None
        if local:
            origin = "http://127.0.0.1:8085"
        else:
            host = simpledialog.askstring(
                "Host account", "Your Tailscale sign-in email", parent=root
            )
            if host is None:
                return
            guest = simpledialog.askstring(
                "Guest account", "Your brother’s Tailscale sign-in email", parent=root
            )
            if guest is None:
                return
        server.player_logins(origin, host, guest)
    finally:
        root.destroy()
    codes = {seat: secrets.token_urlsafe(24) for seat in server.SEATS}
    keys = {seat: sha256(code.encode()).hexdigest() for seat, code in codes.items()}
    print("Checking the game files. Please wait…", flush=True)
    wasm = server.ROOT.parents[2] / "build-web/reader.wasm"
    with server.ThreadingHTTPServer(("127.0.0.1", 8085), server.Handler) as http:
        http.service = server.Service(Path(folder), keys, origin, wasm, host, guest)
        print("Open", origin)
        for seat, code in codes.items():
            print(seat.title(), "code   ", code)
        print("Each authorised player can download and keep these archives.")
        print(
            "Share only the guest code. Close this window to end the session.",
            flush=True,
        )
        if local:
            webbrowser.open(origin)
        http.serve_forever()


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
    except (ValueError, OSError) as exc:
        print("Cannot start room.", exc)
        raise SystemExit(1)
