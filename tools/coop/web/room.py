# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Launch a two-seat invitation room or a loopback preview."""

from hashlib import sha256
import json
import os
from pathlib import Path
import re
import secrets
import shutil
import subprocess
import threading
import webbrowser

import server


def choose_port(config):
    # Check nested foreground sessions too. Never replace an existing route.
    if config is not None and not isinstance(config, dict):
        raise ValueError("Unable to check the server routes.")
    for port in (10000, 8443):
        if not re.search(r"(?<![0-9])" + str(port) + r"(?![0-9])", json.dumps(config)):
            return port
    raise ValueError("Both Funnel ports are busy. Existing routes left alone.")


def relay_output(stream):
    for line in stream:
        print(line, end="", flush=True)


def start_funnel(local):
    exe = (
        str(Path(os.environ["ProgramFiles"]) / "Tailscale" / "tailscale.exe")
        if os.name == "nt"
        else shutil.which("tailscale")
    )
    if not exe or not Path(exe).is_file():
        raise ValueError("Install and sign in to Tailscale on this server first.")
    result = subprocess.run(
        [exe, "serve", "status", "--json"], check=True, capture_output=True, timeout=15
    )
    port = choose_port(json.loads(result.stdout))
    print(
        "Starting the game link. Follow any first-time approval instructions below.",
        flush=True,
    )
    proc = subprocess.Popen(
        [exe, "funnel", f"--https={port}", local],
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        errors="replace",
    )
    try:
        for line in proc.stdout:
            print(line, end="", flush=True)
            match = re.fullmatch(
                r"(https://[a-z0-9.-]+[.]ts[.]net:" + str(port) + r")/?", line.strip()
            )
            if match:
                threading.Thread(
                    target=relay_output,
                    args=(proc.stdout,),
                    daemon=True,
                ).start()
                return proc, match[1]
        raise ValueError(
            "Funnel did not return a game address. Check Tailscale permissions."
        )
    except BaseException:
        stop(proc)
        raise


def stop(proc):
    if proc and proc.poll() is None:
        proc.terminate()
        try:
            proc.wait(timeout=4)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()


def main():
    from tkinter import Tk, filedialog, messagebox, ttk

    root = Tk()
    root.withdraw()
    proc = None
    try:
        folder = filedialog.askdirectory(
            title="Choose the TA archives both players may download", mustexist=True
        )
        if not folder:
            return
        online = messagebox.askyesnocancel(
            "TA-COOP",
            "Create an internet invitation?\n\nYes opens a temporary Tailscale Funnel for this room. Anyone with a link and password can download and keep the selected archives.\n\nNo starts a local preview only.",
            parent=root,
        )
        if online is None:
            return
        password = "-".join(secrets.token_hex(3) for _ in range(3))
        invites = {secrets.token_urlsafe(24): seat for seat in server.SEATS}
        codes = {
            seat: password if online else secrets.token_urlsafe(16)
            for seat in server.SEATS
        }
        keys = {s: sha256(c.encode()).hexdigest() for s, c in codes.items()}
        wasm = server.ROOT.parents[2] / "build-web/reader.wasm"
        with server.RoomServer(("127.0.0.1", 0), server.Handler) as http:
            origin = f"http://127.0.0.1:{http.server_port}"
            print("Preparing room...", flush=True)
            if online:
                proc, origin = start_funnel(origin)
            http.service = server.Service(
                Path(folder), keys, origin, wasm, invites=invites if online else None
            )
            threading.Thread(target=http.serve_forever, daemon=True).start()
            try:
                links = {
                    seat: origin + "/#" + key if online else origin
                    for key, seat in invites.items()
                }
                root.title("TA-COOP   /   Room open")
                panel = ttk.Frame(root, padding=22)
                panel.pack()

                def copy(text):
                    root.clipboard_clear()
                    root.clipboard_append(text)

                def row(i, label, value):
                    ttk.Label(panel, text=label).grid(row=i, column=0, sticky="w")
                    field = ttk.Entry(panel, width=54)
                    field.insert(0, value)
                    field.configure(state="readonly")
                    field.grid(row=i, column=1, padx=9, pady=6)
                    ttk.Button(panel, text="Copy", command=lambda: copy(value)).grid(
                        row=i, column=2
                    )

                if online:
                    row(0, "Guest link", links["guest"])
                    row(1, "Room password", password)
                    row(2, "Your private link", links["host"])
                    note = "Send the guest link and password separately. Keep your private link to yourself."
                else:
                    row(0, "Local address", origin)
                    row(1, "Host password", codes["host"])
                    row(2, "Guest password", codes["guest"])
                    note = "Open the local address in two separate browser profiles."
                ttk.Label(panel, text=note).grid(row=3, columnspan=3, pady=12)
                ttk.Button(
                    panel,
                    text="Open my room",
                    command=lambda: webbrowser.open(links["host"]),
                ).grid(row=4, column=0)
                ttk.Button(panel, text="End room", command=root.quit).grid(
                    row=4, column=2
                )

                def monitor():
                    if proc and proc.poll() is not None:
                        messagebox.showerror(
                            "Room closed",
                            "The Tailscale connection ended.",
                            parent=root,
                        )
                        root.quit()
                    else:
                        root.after(1000, monitor)

                root.protocol("WM_DELETE_WINDOW", root.quit)
                root.deiconify()
                monitor()
                root.mainloop()
            finally:
                http.shutdown()
    finally:
        stop(proc)
        root.destroy()


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
    except (ValueError, OSError, subprocess.SubprocessError) as exc:
        print("Cannot start room.", exc)
        raise SystemExit(1)
