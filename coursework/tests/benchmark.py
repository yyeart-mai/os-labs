import csv
import math
import re
import select
import statistics
import time
from contextlib import closing

from chat import Chat

DELIVERY = re.compile(rb"\[u(\d+)\] (sample|load)(\d+)")
COUNTS = (2, 5, 10, 20)
REPEATS = 5
FIELDS = ("clients", "run", "mode", "sent", "received", "missing", "median_ms",
          "p95_ms", "max_ms", "messages_per_second", "background_sent")


def experiment(clients, mode):
    n = len(clients)
    delayed = mode in ("scheduled", "loaded")
    total = 5 * n if delayed else (200 if mode == "single" else 1000)
    window = 1 if mode == "single" else 8 * n
    pending = {}
    timings = []
    sent = background = 0
    terminals = {c.fd: i for i, c in enumerate(clients)}
    started = time.monotonic()
    stop_load = started + 1.05
    last_received = started

    def send(index, sample):
        source = index % n
        target = (source + 1) % n
        tag = "sample" if sample else "load"
        if sample:
            pending[index] = time.monotonic() + int(delayed)
        command = "/schedule" if delayed and sample else "/send"
        delay = "1 " if delayed and sample else ""
        clients[source].send(f"{command} u{target} {delay}{tag}{index}")

    while sent < total or pending or mode == "loaded" and time.monotonic() < stop_load:
        while sent < total and len(pending) < window:
            send(sent, True)
            sent += 1
        if mode == "loaded" and not background:
            for i in range(n):
                send(i, False)
                background += 1
        left = started + 5 - time.monotonic()
        if left <= 0:
            break
        for fd in select.select(list(terminals), [], [], min(left, 0.1))[0]:
            recipient = terminals[fd]
            client = clients[recipient]
            while True:
                match = client.expect(rb"([^\n]*)\n")
                now = time.monotonic()
                line = match[1]
                delivery = DELIVERY.fullmatch(line)
                if delivery:
                    sender, tag, index = delivery.groups()
                    source = int(sender)
                    index = int(index)
                    if source != index % n or (source + 1) % n != recipient:
                        raise ValueError(f"Unexpected route: {line!r}")
                    if tag == b"sample":
                        timings.append((now - pending.pop(index)) * 1000)
                        last_received = now
                    elif now < stop_load:
                        send(index, False)
                        background += 1
                elif line not in (b"Message scheduled.", b"Message sent."):
                    raise ValueError(f"Unexpected reply: {line!r}")
                if b"\n" not in client.buffer:
                    break

    timings.sort()
    measures = ("", "", "")
    if timings:
        measures = (statistics.median(timings), timings[math.ceil(0.95 * len(timings)) - 1],
                    timings[-1])
    rate = "" if delayed or not timings else len(timings) / (last_received - started)
    return (sent, len(timings), len(pending), *measures, rate, background)


def main():
    with open("results.csv", "w", newline="") as output:
        writer = csv.writer(output, lineterminator="\n")
        writer.writerow(FIELDS)
        for count in COUNTS:
            for run in range(1, REPEATS + 1):
                for mode in ("single", "burst", "scheduled", "loaded"):
                    with closing(Chat()) as chat:
                        clients = [chat.spawn(f"u{i}") for i in range(count)]
                        result = experiment(clients, mode)
                    writer.writerow((count, run, mode, *result))
                    output.flush()
                print(f"{count} clients, run {run}/{REPEATS}", flush=True)


if __name__ == "__main__":
    main()
