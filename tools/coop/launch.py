# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Pick the local game files and show the guest link on a desktop."""

from pathlib import Path
import socket
import threading
import tkinter as tk
from tkinter import filedialog, messagebox, ttk

from host import private_address, run


def addresses():
    choices = ["127.0.0.1", "Tailscale"]
    try:
        addresses = socket.getaddrinfo(socket.gethostname(), None, socket.AF_INET)
    except OSError:
        return choices
    for address in addresses:
        ip = address[4][0]
        if ip not in choices and private_address(ip):
            choices.append(ip)
    return choices


def main(engine=None, archives_folder=None):
    root = tk.Tk()
    root.title("TA • Campaign co-op")
    root.resizable(False, False)
    panel = ttk.Frame(root, padding=24)
    panel.grid()
    ttk.Label(panel, text="Campaign co-op", font=("Segoe UI", 18, "bold")).grid(
        row=0, column=0, columnspan=2, sticky="w"
    )
    ttk.Label(panel, text="One army   /   Two players   /   Host setup").grid(
        row=1, column=0, columnspan=2, sticky="w", pady=(0, 16)
    )

    def choose(row, label, picker):
        value = tk.StringVar()

        def browse():
            path = picker(title=label)
            if path:
                value.set(path)

        ttk.Label(panel, text=label).grid(row=row, column=0, sticky="w")
        ttk.Entry(panel, width=55, textvariable=value).grid(row=row + 1, column=0, pady=(3, 12))
        ttk.Button(panel, text="Browse", command=browse).grid(
            row=row + 1, column=1, padx=(10, 0), pady=(3, 12)
        )
        return value

    exe = choose(2, "Open Annihilation executable", filedialog.askopenfilename)
    folder = choose(
        4, "Game archives folder (leave blank for an existing install)", filedialog.askdirectory
    )
    if engine:
        exe.set(str(engine))
    if archives_folder:
        folder.set(str(archives_folder))
    ips = addresses()
    ip = tk.StringVar(value=ips[0])
    ttk.Label(panel, text="Host address • Tailscale for remote play or a LAN address locally").grid(
        row=6, column=0, columnspan=2, sticky="w"
    )
    ttk.Combobox(panel, values=ips, textvariable=ip, state="readonly").grid(
        row=7, column=0, sticky="w", pady=(4, 8)
    )
    ttk.Label(
        panel, text="Use only on a trusted network. Anyone with the link can give orders."
    ).grid(row=8, column=0, columnspan=2, sticky="w")
    invite = tk.StringVar()
    status = tk.StringVar(value="127.0.0.1 keeps play local. Tailscale uses TCP 47831.")
    ttk.Label(panel, textvariable=status, wraplength=440).grid(
        row=9, column=0, columnspan=2, sticky="w", pady=10
    )
    ttk.Entry(panel, width=55, textvariable=invite, state="readonly").grid(row=10, column=0)

    def copy():
        root.clipboard_clear()
        root.clipboard_append(invite.get())

    copy_button = ttk.Button(panel, text="Copy link", command=copy, state="disabled")
    copy_button.grid(row=10, column=1, padx=(10, 0))

    def finished(reason):
        copy_button.config(state="disabled")
        invite.set("")
        start.config(state="normal")
        status.set(reason)

    def ready(link):
        invite.set(link)
        copy_button.config(state="normal")
        status.set(
            "Share the link with player two. Start a campaign in the game. Exit the game to stop sharing."
        )

    def worker(game, archives, address):
        try:
            run(game, None, archives, address, lambda link: root.after(0, ready, link))
            root.after(0, finished, "Game closed. The invite has expired.")
        except (OSError, ValueError, EOFError) as error:
            root.after(0, finished, str(error))

    def launch():
        game = Path(exe.get())
        archives = Path(folder.get()) if folder.get() else None
        if not game.is_file() or (archives and not archives.is_dir()):
            messagebox.showerror("Game files", "Choose the executable and a valid folder.")
            return
        start.config(state="disabled")
        status.set("Starting the game…")
        threading.Thread(target=worker, args=(game, archives, ip.get()), daemon=True).start()

    def close():
        if start.instate(["disabled"]):
            messagebox.showinfo(
                "Campaign co-op", "Exit the game first so you can save your mission."
            )
        else:
            root.destroy()

    start = ttk.Button(panel, text="Launch game", command=launch)
    start.grid(row=11, column=0, columnspan=2, sticky="ew", pady=(16, 0))
    root.protocol("WM_DELETE_WINDOW", close)
    root.mainloop()


if __name__ == "__main__":
    main()
