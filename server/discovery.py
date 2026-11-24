"""UDP auto-discovery & background listener for ESP32 SuperMini on local WiFi."""

from __future__ import annotations

import json
import socket
import threading
import time
from typing import Callable


DISCOVERY_PORT = 5555
DISCOVER_MAGIC = b"RESUEPLU_DISCOVER"


class Esp32DiscoveryService:
    def __init__(
        self,
        on_telemetry: Callable[[dict], None],
        port: int = DISCOVERY_PORT,
    ) -> None:
        self._on_telemetry = on_telemetry
        self._port = port
        self._lock = threading.Lock()
        self._devices: dict[str, dict] = {}
        self._running = False
        self._thread: threading.Thread | None = None

    def start(self) -> None:
        if self._running:
            return
        self._running = True
        self._thread = threading.Thread(target=self._listen_loop, daemon=True)
        self._thread.start()

    def stop(self) -> None:
        self._running = False

    def scan_once(self, timeout: float = 0.8) -> list[dict]:
        """Broadcast discovery probe on WiFi LAN and return known devices."""
        try:
            sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            sock.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
            sock.settimeout(timeout)
            sock.sendto(DISCOVER_MAGIC, ("255.255.255.255", self._port))

            deadline = time.monotonic() + timeout
            while time.monotonic() < deadline:
                try:
                    data, addr = sock.recvfrom(1024)
                    self._handle_packet(data, addr[0])
                except socket.timeout:
                    break
            sock.close()
        except OSError:
            pass
        return self.get_devices()

    def get_devices(self) -> list[dict]:
        now = time.time()
        with self._lock:
            return [
                {**dev, "stale": (now - dev.get("last_seen", 0)) > 15}
                for dev in self._devices.values()
            ]

    def _handle_packet(self, data: bytes, sender_ip: str) -> None:
        try:
            payload = json.loads(data.decode("utf-8", errors="ignore"))
        except json.JSONDecodeError:
            return

        if not isinstance(payload, dict) or payload.get("device") != "resueplu-esp32":
            return

        ip = payload.get("ip") or sender_ip
        with self._lock:
            self._devices[ip] = {
                "device": "resueplu-esp32",
                "ip": ip,
                "port": payload.get("port", 80),
                "connected": payload.get("connected", True),
                "last_seen": time.time(),
            }

        if "bpm" in payload or "motion_delta_mg" in payload:
            self._on_telemetry(payload)

    def _listen_loop(self) -> None:
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        try:
            sock.bind(("0.0.0.0", self._port))
        except OSError:
            sock.close()
            return

        sock.settimeout(1.0)
        last_probe = 0.0
        while self._running:
            if time.time() - last_probe > 10.0:
                self.scan_once(timeout=0.25)
                last_probe = time.time()
            try:
                data, addr = sock.recvfrom(2048)
                self._handle_packet(data, addr[0])
            except socket.timeout:
                continue
            except OSError:
                break
        sock.close()
