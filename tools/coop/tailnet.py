# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only
"""Find the local Tailscale interface without changing the machine's settings."""

import ipaddress
import json
import os
from pathlib import Path
import shutil
import subprocess

PORT = 47831


def status_info():
    """Only trust an address reported by a running local Tailscale client."""
    if os.name == "nt":
        exe = Path(os.environ.get("ProgramW6432", r"C:\Program Files")) / "Tailscale" / "tailscale.exe"
        flags = subprocess.CREATE_NO_WINDOW
    else:
        exe = shutil.which("tailscale")
        flags = 0
    if not exe:
        return None
    try:
        result = subprocess.run(
            [str(exe), "status", "--json"], timeout=5, check=True, capture_output=True,
            creationflags=flags, stdin=subprocess.DEVNULL,
        )
        status = json.loads(result.stdout)
        if status.get("BackendState") != "Running":
            return None
        return status
    except (ValueError, OSError, subprocess.SubprocessError, TypeError, AttributeError):
        return None
    return None


def peers():
    status = status_info() or {}
    return {ip for node in (status.get("Peer") or {}).values()
            for ip in (node.get("TailscaleIPs") or [])}


def local_ip():
    status = status_info() or {}
    addresses = status.get("TailscaleIPs") or status.get("Self", {}).get("TailscaleIPs", [])
    for address in addresses:
        try:
            ip = ipaddress.ip_address(address)
        except ValueError:
            continue
        if ip in ipaddress.ip_network("100.64.0.0/10"):
            return str(ip)
    return None


def require_ip():
    ip = local_ip()
    if ip is None:
        raise ValueError("Connect Tailscale on this PC and try again. No LAN fallback was used.")
    return ip
