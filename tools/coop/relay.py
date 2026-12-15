# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Run a single game relay independently of other services on a Tailscale node."""

import getpass
import http.client
import ipaddress
import json
import re
from urllib.parse import urlsplit

import tailnet
from host import serve


class Interrupted(ValueError):
    pass


class Forward:
    """Forward the two authenticated game operations to one fixed Tailscale peer."""

    def __init__(self, invite):
        url = urlsplit(invite.strip())
        ip = ipaddress.IPv4Address(url.hostname or "")
        if (ip not in ipaddress.ip_network("100.64.0.0/10")
                or url.scheme != "http" or url.port != tailnet.PORT
                or url.username is not None or url.path != "/" or url.query
                or not re.fullmatch(r"[A-Za-z0-9_-]{32}", url.fragment)):
            raise ValueError("Paste the complete Tailscale invite from Host co-op.")
        self.native = False
        self.peer = str(ip)
        self.auth = "Bearer " + url.fragment

    def handle(self, path, data):
        if path not in (("/state", "/turn") if self.native else ("/state", "/order")) or not isinstance(data, dict):
            raise ValueError("Unsupported game request.")
        conn = http.client.HTTPConnection(self.peer, tailnet.PORT, timeout=10)
        try:
            conn.request("POST", path, json.dumps(data, separators=(",", ":")),
                         {"Authorization": self.auth, "Content-Type": "application/json"})
            response = conn.getresponse()
            if response.status == 403:
                raise ValueError("Host invite expired. Restart the relay with the new invite.")
            if response.status not in (200, 400):
                raise ValueError("Game host unavailable.")
            result = json.loads(response.read(16 * 1024 * 1024))
            if not isinstance(result, dict):
                raise ValueError("Invalid response from game host.")
            if response.status != 200:
                raise ValueError(str(result.get("error", "Order refused."))[:250])
            return result
        except http.client.HTTPException as error:
            raise Interrupted("Connection to game host interrupted.") from error
        finally:
            conn.close()


def connect(invite):
    address = tailnet.require_ip()
    remote = Forward(invite)
    if address == remote.peer or remote.peer not in tailnet.peers():
        raise ValueError("The gaming PC must be another visible peer on this tailnet.")
    # Check the invitation before opening the listener. Never retry an order.
    remote.native = remote.handle("/state", {}).get("native") is True
    return serve(remote, (address, tailnet.PORT))


def console():
    server, link = connect(getpass.getpass("Paste the gaming PC invite (hidden): "))
    try:
        print("Player two invite:", link, flush=True)
        input("Press Enter to stop sharing. ")
    finally:
        server.shutdown()
        server.server_close()


def desktop():
    from tkinter import Tk, StringVar, ttk, messagebox
    import threading

    root = Tk()
    root.title("TA • Tailscale relay")
    panel = ttk.Frame(root, padding=22)
    panel.grid()
    ttk.Label(panel, text="Gaming PC invite", font=("Segoe UI", 13, "bold")).grid(sticky="w")
    source = StringVar()
    field = ttk.Entry(panel, textvariable=source, width=64, show="*")
    field.grid(pady=10)
    field.focus_set()
    status = StringVar(value="Paste the link from Host co-op on the gaming PC.")
    ttk.Label(panel, textvariable=status, wraplength=420).grid(sticky="w")
    destination = StringVar()
    ttk.Entry(panel, textvariable=destination, width=64, state="readonly").grid(pady=10)
    server = None
    busy = False

    def copy():
        root.clipboard_clear()
        root.clipboard_append(destination.get())

    def complete(result, error):
        nonlocal server, busy
        busy = False
        button.configure(state="normal")
        if error:
            status.set(error)
            return
        server, link = result
        source.set("")
        field.configure(state="disabled")
        destination.set(link)
        status.set("Connected. Give the link below to player two and leave this window open.")
        share.configure(state="normal")
        button.configure(text="Stop relay")

    def worker(invite):
        try:
            root.after(0, complete, connect(invite), None)
        except (OSError, ValueError) as error:
            root.after(0, complete, None, str(error))

    def toggle():
        nonlocal busy, server
        if server:
            server.shutdown()
            server.server_close()
            server = None
            destination.set("")
            field.configure(state="normal")
            share.configure(state="disabled")
            status.set("Stopped. Paste a fresh host link to play again.")
            button.configure(text="Start relay")
            return
        busy = True
        button.configure(state="disabled")
        status.set("Checking Tailscale and the host invite…")
        threading.Thread(target=worker, args=(source.get(),), daemon=True).start()

    def close():
        if busy:
            messagebox.showinfo("TA-COOP", "The host connection check is still running.")
            return
        if server:
            toggle()
        root.destroy()

    share = ttk.Button(panel, text="Copy player two link", command=copy, state="disabled")
    share.grid(sticky="ew")
    button = ttk.Button(panel, text="Start relay", command=toggle)
    button.grid(sticky="ew", pady=8)
    root.protocol("WM_DELETE_WINDOW", close)
    root.mainloop()


if __name__ == "__main__":
    console()
