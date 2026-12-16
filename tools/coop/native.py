# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Two local engines exchange ordered campaign inputs over Tailscale."""

import hashlib
import os
from pathlib import Path
import re
import secrets
import subprocess
import tempfile
import threading
import time

import editions
import host
import relay
import tailnet


def fingerprint(args):
    digest = hashlib.sha256(b"campaign-v1")
    for path in [Path(args[0])] + [
        Path(args[i + 1]) for i, flag in enumerate(args) if flag == "--archive"
    ]:
        digest.update(path.name.lower().encode() + b"\0")
        with path.open("rb") as data:
            digest.update(hashlib.file_digest(data, "sha256").digest())
    if "--archive" not in args and "--game-dir" in args:
        demo = editions.demo_file(Path(args[args.index("--game-dir") + 1]))
        if not demo:
            raise ValueError("Could not verify the demo.")
        digest.update(bytes.fromhex(editions.DEMO_DIGEST))
    return digest.hexdigest()


def parse(batch):
    if (
        not isinstance(batch, str)
        or len(batch) > 500000
        or not re.fullmatch(r"[0-9 -]+(\n[0-9 -]+)*\n", batch)
    ):
        raise ValueError("Invalid turn format.")
    header, *rows = batch.splitlines()
    if (
        not re.fullmatch(r"[0-9]{1,10} [0-9]{1,10} [0-9]{1,10} [0-9]{1,20}", header)
        or len(rows) > 4096
    ):
        raise ValueError("Invalid turn header.")
    for row in rows:
        fields = row.split(" ")
        if len(fields) != 13 or any(
            not re.fullmatch("-?[0-9]{1,10}", x) for x in fields
        ):
            raise ValueError("Invalid order.")
        values = list(map(int, fields))
        if (
            not all(
                0 <= v <= limit
                for v, limit in zip(values, [18, 65535, 65535, 65535, 255, 3])
            )
            or any(abs(v) > 1000 for v in values[6:8])
            or any(v not in (0, 1) for v in values[8:10])
            or any(abs(v) > 2147483647 for v in values[10:])
        ):
            raise ValueError("Order out of range.")
    return header, rows


def deliver(folder, local, other, guest=False):
    header, own = parse(local)
    peer, remote = parse(other)
    if header != peer:
        raise ValueError(
            "Games differ. Exit both games and restart with the same mission and difficulty."
        )
    rows = remote + own if guest else own + remote
    tmp = folder / "incoming"
    tmp.write_text(
        " ".join(header.split()[:2])
        + f" {len(rows)}\n"
        + "".join(row + "\n" for row in rows),
        encoding="ascii",
    )
    (folder / "out").unlink()
    tmp.replace(folder / "in")


class Turns:
    native = True

    def __init__(self, folder, digest, report):
        self.folder = folder
        self.digest = digest
        self.report = report
        self.lock = threading.Lock()
        self.player = self.last = self.reply = self.error = None

    def handle(self, path, data):
        if path == "/state":
            return {"native": True}
        if (
            path != "/turn"
            or not isinstance(data.get("player"), str)
            or len(data["player"]) != 32
        ):
            raise ValueError("Use Join native co-op.")
        if data.get("digest") != self.digest:
            raise ValueError(
                "Use matching builds and game archives. Try Base game only on both PCs."
            )
        with self.lock:
            if self.player is None:
                self.player = data["player"]
                self.report(
                    "Connected. Both choose the same New Campaign mission and difficulty."
                )
            if self.player != data["player"]:
                raise ValueError("Another player has joined.")
            if self.error:
                raise ValueError(self.error)
            if "batch" not in data:
                return {"ready": True}
            batch = data["batch"]
            header, _ = parse(batch)
            if batch == self.last:
                return self.reply
            if self.last and tuple(map(int, header.split()[:2])) <= tuple(
                map(int, self.last.splitlines()[0].split()[:2])
            ):
                raise ValueError("Stale turn.")
            for _ in range(40):
                try:
                    local = (self.folder / "out").read_text(encoding="ascii")
                    break
                except FileNotFoundError:
                    time.sleep(0.005)
            else:
                return {"wait": True}
            try:
                deliver(self.folder, local, batch)
            except ValueError as error:
                self.error = str(error)
                self.report(self.error)
                raise
            self.last = batch
            self.reply = {"batch": local}
            if int(header.split()[1]) % 20 == 0:
                self.report("Playing together • tick " + header.split()[2])
            return self.reply


def exchange(folder, remote, identity, process, report):
    while process.poll() is None:
        try:
            local = (folder / "out").read_text(encoding="ascii")
        except FileNotFoundError:
            time.sleep(0.005)
            continue
        started = time.monotonic()
        while process.poll() is None:
            try:
                response = remote.handle("/turn", dict(identity, batch=local))
                if not response.get("wait"):
                    deliver(folder, local, response["batch"], True)
                    if int(local.split()[1]) % 20 == 0:
                        report("Playing together • tick " + local.split()[2])
                    break
            except (TimeoutError, ConnectionError, relay.Interrupted):
                time.sleep(0.25)
            if time.monotonic() - started > 4:
                report(
                    "Waiting for host. Check the game, pause and relay on the other PC."
                )


def desktop(engine, folder, join):
    from tkinter import Tk, StringVar, ttk, messagebox

    root = Tk()
    root.title("TA • Native campaign co-op (beta)")
    panel = ttk.Frame(root, padding=20)
    panel.grid()
    status = StringVar(
        value=(
            "Paste the private invite below."
            if join
            else "Start hosting to create an invite."
        )
    )
    invite = StringVar()
    ttk.Label(
        panel,
        text="Join campaign" if join else "Host campaign",
        font=("Segoe UI", 15, "bold"),
    ).grid(sticky="w")
    ttk.Label(
        panel,
        text="Both players choose the same campaign and difficulty. Leave this window open.",
    ).grid(pady=8)
    field = ttk.Entry(
        panel, textvariable=invite, width=74, state="normal" if join else "readonly"
    )
    field.grid(sticky="ew")
    ttk.Label(panel, textvariable=status, wraplength=460).grid(pady=10, sticky="w")
    from tkinter import BooleanVar

    base_only = BooleanVar(value=False)
    if "totala1.hpi" in editions.archives(folder):
        ttk.Checkbutton(
            panel,
            text="Base game only • both players must select this to skip expansions and mods",
            variable=base_only,
        ).grid(sticky="w")
    busy = False

    def copy():
        root.clipboard_clear()
        root.clipboard_append(invite.get())

    def report(text):
        root.after(0, status.set, text)

    def finish(message):
        nonlocal busy
        busy = False
        status.set(message)
        start.configure(state="normal")
        if not join:
            share.configure(state="disabled")
            invite.set("")

    def worker(link, base):
        server = process = None
        message = "Game closed. Start a new session to play again."
        try:
            address = tailnet.require_ip()
            with tempfile.TemporaryDirectory(prefix="ta-turns-") as tmp:
                work = Path(tmp)
                empty = work / "empty"
                empty.mkdir()
                args = host.command(
                    engine, None, folder, empty, guest=False, base_only=base
                ) + [
                    "--skip-intro",
                    "--seed",
                    "73517",
                ]
                digest = fingerprint(args)
                if join:
                    remote = relay.Forward(link)
                    if remote.peer not in tailnet.peers():
                        raise ValueError(
                            "The invite must be from a visible Tailscale peer."
                        )
                    remote.native = True
                    identity = {"player": secrets.token_hex(16), "digest": digest}
                    if not remote.handle("/turn", identity).get("ready"):
                        raise ValueError("Use an invite from Host native co-op.")
                    report(
                        "Connected. Start the same mission and difficulty as the host."
                    )
                else:
                    server, url = host.serve(
                        Turns(work, digest, report), (address, tailnet.PORT)
                    )
                    root.after(0, invite.set, url)
                    root.after(0, lambda: share.configure(state="normal"))
                    report(
                        "Copy the invite for the relay or player two. Waiting for player two…"
                    )
                try:
                    process = subprocess.Popen(
                        args,
                        cwd=engine.parent,
                        env=dict(os.environ, TA_COOP_SESSION=tmp),
                    )
                    if join:
                        exchange(work, remote, identity, process, report)
                except Exception as error:
                    report(str(error) + " Close the game to reconnect.")
                    raise
                finally:
                    if process is not None and process.wait():
                        message = "Game stopped unexpectedly. Check your game data."
                    if server:
                        server.shutdown()
                        server.server_close()
        except Exception as error:
            message = str(error)
        root.after(0, finish, message)

    def begin():
        nonlocal busy
        busy = True
        start.configure(state="disabled")
        status.set("Checking Tailscale and game files…")
        threading.Thread(
            target=worker, args=(invite.get(), base_only.get()), daemon=True
        ).start()

    def close():
        if busy:
            messagebox.showinfo(
                "TA-COOP", "Exit the game first. Both players need the launcher."
            )
        else:
            root.destroy()

    if not join:
        share = ttk.Button(panel, text="Copy invite", command=copy, state="disabled")
        share.grid(sticky="ew")
    start = ttk.Button(panel, text="Join" if join else "Start hosting", command=begin)
    start.grid(sticky="ew", pady=6)
    root.protocol("WM_DELETE_WINDOW", close)
    root.mainloop()
