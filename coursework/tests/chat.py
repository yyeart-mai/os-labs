import os
import pty
import re
import select
import subprocess
import termios
import time
from pathlib import Path

BUILD = Path(os.environ.get("CHAT_BUILD", "build")).resolve()
TIMEOUT = 10


class Stream:
    def __init__(self, fd):
        self.fd = fd
        self.buffer = b""

    def expect(self, pattern, timeout=TIMEOUT):
        deadline = time.monotonic() + timeout
        while True:
            match = re.search(pattern, self.buffer)
            if match:
                self.buffer = self.buffer[match.end():]
                return match
            left = deadline - time.monotonic()
            if left <= 0 or not select.select([self.fd], [], [], left)[0]:
                raise TimeoutError(f"Expected {pattern!r}, got {self.buffer[-300:]!r}")
            data = os.read(self.fd, 8192)
            if not data:
                raise EOFError(self.buffer)
            self.buffer += data.replace(b"\r", b"")


class Terminal(Stream):
    def __init__(self):
        master, self.slave = pty.openpty()
        super().__init__(master)
        self.path = os.ttyname(self.slave)
        flags = termios.tcgetattr(self.slave)
        flags[3] &= ~termios.ECHO
        termios.tcsetattr(self.slave, termios.TCSANOW, flags)

    def send(self, line):
        os.write(self.fd, (line + "\n").encode())

    def login(self, name):
        self.send(name)
        self.expect(f"Connected as {name}\n".encode())

    def close(self):
        os.close(self.fd)
        os.close(self.slave)


class Chat:
    def __init__(self):
        self.process = subprocess.Popen(
            [BUILD / "server"], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, bufsize=0
        )
        self.server = Stream(self.process.stdout.fileno())
        self.terminals = []

    def command(self, line):
        self.process.stdin.write((line + "\n").encode())

    def spawn(self, name=None):
        client = Terminal()
        self.terminals.append(client)
        self.command("/spawn " + client.path)
        match = self.server.expect(rb"Client started: (\d+)\n")
        client.pid = int(match[1])
        client.expect(b"Login: ")
        if name:
            client.login(name)
        return client

    def close(self):
        try:
            if self.process.poll() is None:
                self.command("/exit")
            try:
                output = self.process.communicate(timeout=TIMEOUT)[0]
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.communicate()
                raise
            if self.process.returncode:
                raise RuntimeError(f"Server failed: {self.process.returncode}, {output!r}")
        finally:
            for terminal in self.terminals:
                terminal.close()
