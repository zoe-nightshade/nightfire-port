"""UDP proxy that adds delay, correlated jitter and loss between Arena peers."""

from __future__ import annotations

import heapq
import math
import random
import select
import socket
import threading
import time


class LinkProxy:
    """Guests connect to `port`. Every guest gets its own socket towards the host.

    `jitter_ms` is the mean absolute change between separate round trips, as the
    game reports it. The extra delay drifts over about 100 ms and packets keep
    their order, like a queue on a busy link. Loss applies in each direction.
    """

    CORRELATION_S = 0.1

    def __init__(self, host_port: int, rtt_ms: float, jitter_ms: float, loss: float, seed: int = 1):
        self.host = ("127.0.0.1", host_port)
        self.base = rtt_ms / 2000
        # For normal noise E|a - b| = 2 sigma / sqrt(pi), split over two directions.
        self.sigma = jitter_ms / 1000 * math.sqrt(math.pi) / 2 / math.sqrt(2)
        self.loss = loss
        self.random = random.Random(seed)
        self.listener = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.listener.bind(("127.0.0.1", 0))
        self.port = self.listener.getsockname()[1]
        self.upstream: dict[tuple[str, int], socket.socket] = {}
        self.noise: dict[object, tuple[float, float, float]] = {}
        self.pending: list = []
        self.count = self.dropped = 0
        self.stopped = threading.Event()
        self.worker = threading.Thread(target=self.serve, daemon=True)
        self.worker.start()

    def queue(self, direction: object, sender: socket.socket, target: tuple[str, int], data: bytes) -> None:
        now = time.monotonic()
        value, at, last = self.noise.get(direction, (self.random.gauss(0, 1), now, 0.0))
        keep = math.exp(-(now - at) / self.CORRELATION_S)
        value = value * keep + self.random.gauss(0, 1) * math.sqrt(1 - keep * keep)
        due = max(last, now + max(self.base * 0.5, self.base + self.sigma * value))
        self.noise[direction] = (value, now, due)
        self.count += 1
        if self.random.random() < self.loss:
            self.dropped += 1
            return
        heapq.heappush(self.pending, (due, self.count, sender, target, data))

    def serve(self) -> None:
        clients: dict[socket.socket, tuple[str, int]] = {}
        while not self.stopped.is_set():
            wait = min(0.05, max(0.0, self.pending[0][0] - time.monotonic())) if self.pending else 0.05
            for ready in select.select([self.listener, *clients], [], [], wait)[0]:
                try:
                    data, source = ready.recvfrom(4096)
                except OSError:
                    continue
                if ready is self.listener:
                    if source not in self.upstream:
                        self.upstream[source] = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
                        self.upstream[source].bind(("127.0.0.1", 0))
                        clients[self.upstream[source]] = source
                    self.queue(("up", source), self.upstream[source], self.host, data)
                else:
                    self.queue(("down", clients[ready]), self.listener, clients[ready], data)
            while self.pending and self.pending[0][0] <= time.monotonic():
                _, _, sender, target, data = heapq.heappop(self.pending)
                try:
                    sender.sendto(data, target)
                except OSError:
                    pass

    def close(self) -> None:
        self.stopped.set()
        self.worker.join()
        self.listener.close()
        for upstream in self.upstream.values():
            upstream.close()
