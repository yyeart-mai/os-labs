import os
import select
import shutil
import signal
import subprocess
import tempfile
import time
import unittest

from chat import BUILD, Chat, Stream, Terminal


class ChatTests(unittest.TestCase):
    def setUp(self):
        self.chat = Chat()
        self.addCleanup(self.chat.close)
        self.chat.server.expect(b"Commands: .*\n")

    def assert_quiet(self, client, seconds=0.1):
        self.assertFalse(client.buffer)
        self.assertFalse(select.select([client.fd], [], [], seconds)[0])

    def test_terminal_validation(self):
        for path in ("/no/such/terminal", "/dev/null"):
            self.chat.command("/spawn " + path)
            self.chat.server.expect(b"Error: terminal")
        a = self.chat.spawn("alice")
        self.chat.command("/spawn " + a.path)
        self.chat.server.expect(b"Error: terminal in use")
        self.chat.command("/clients")
        self.chat.server.expect(b"alice online\nEnd of clients")

    def test_terminal_aliases(self):
        terminal = Terminal()
        self.addCleanup(terminal.close)
        with tempfile.TemporaryDirectory() as directory:
            alias = os.path.join(directory, "terminal")
            os.symlink(terminal.path, alias)
            for path in (alias, "/dev/../" + terminal.path.lstrip("/"),
                         terminal.path + "/..", terminal.path + "x"):
                self.chat.command("/spawn " + path)
                self.chat.server.expect(b"Error: terminal: .*\n")

    def test_command_spaces_and_missing_fields(self):
        a = self.chat.spawn("alice")
        for line in ("", "   ", "/send    ", "/schedule me", "/send me    "):
            a.send(line)
            a.expect(b"Error: .*\n")
        a.send("/send   me    one  two")
        a.expect(rb"\[alice\] one  two\n")
        a.send("/schedule me 86400 later")
        a.expect(b"Message scheduled.")

    def test_login_and_eof(self):
        a = self.chat.spawn("alice")
        b = self.chat.spawn()
        for bad in ("", "user name", "me", "z" * 33):
            b.send(bad)
            b.expect(b"invalid login.*\nLogin: ")
        b.send("alice")
        b.expect(b"login taken\nLogin: ")
        os.write(a.fd, b"\x04")
        a.expect(b"Disconnected")
        b.login("alice")

    def test_private_messages(self):
        a, b, c = [self.chat.spawn(name) for name in ("alice", "bob", "eve")]
        a.send("/send bob Привет от Алисы")
        a.expect(b"Message sent.")
        b.expect(rb"\[alice\] " + "Привет от Алисы".encode())
        self.assert_quiet(c)
        b.send("/send alice [eve] test")
        a.expect(rb"\[bob\] \[eve\] test")
        a.send("/send missing test")
        a.expect(b"recipient offline")

    def test_invalid_commands_and_long_lines(self):
        a = self.chat.spawn("alice")
        for cmd in ("/unknown", "/send", "/send bob", "/schedule me -1 text",
                    "/schedule me 0 a", "/schedule me 86401 b", "/schedule me 1x c",
                    "/schedule me 999999999999999999999 d", "/schedule me 1"):
            a.send(cmd)
            a.expect(b"Error: .*\n")
        a.send("z" * 800 + "/exit")
        a.expect(b"invalid line")
        a.send("/send me " + "x" * 759)
        a.expect(rb"\[alice\] x{759}\n")

    def test_scheduling_and_sender_exit(self):
        a, b = self.chat.spawn("alice"), self.chat.spawn("bob")
        start = time.monotonic()
        for delay, text in [(2, "last"), (1, "first"), (1, "second")]:
            a.send(f"/schedule bob {delay} {text}")
            a.expect(b"Message scheduled.")
        a.send("/exit")
        a.expect(b"Disconnected")
        for delay, text in [(1, "first"), (1, "second"), (2, "last")]:
            result = b.expect(rb"\[alice\] (\w+)\n")
            self.assertEqual(result[1], text.encode())
            self.assertGreaterEqual(time.monotonic() - start, delay)

    def test_offline_delivery_once(self):
        a, b = self.chat.spawn("alice"), self.chat.spawn("bob")
        a.send("/schedule me 1 reminder")
        a.expect(b"Message scheduled.")
        b.send("/schedule alice 1 letter")
        b.expect(b"Message scheduled.")
        a.send("/exit")
        a.expect(b"Disconnected")
        time.sleep(1.1)
        again = self.chat.spawn("alice")
        again.expect(rb"\[alice\] reminder\n\[bob\] letter\n")
        again.send("/exit")
        again.expect(b"Disconnected")
        self.assert_quiet(self.chat.spawn("alice"))

    def test_crash_and_reuse(self):
        a, b = self.chat.spawn("alice"), self.chat.spawn("bob")
        os.kill(a.pid, signal.SIGKILL)
        self.chat.server.expect(b"Disconnected: alice")
        new = self.chat.spawn("alice")
        b.send("/send alice online")
        new.expect(rb"\[bob\] online")

    def test_backpressure(self):
        a, b, c = [self.chat.spawn(name) for name in ("alice", "bob", "eve")]
        os.kill(b.pid, signal.SIGSTOP)
        try:
            for _ in range(600):
                a.send("/send bob " + "x" * 700)
                if a.expect(rb"(Message sent.|Error: recipient busy)\n")[1].startswith(b"Error"):
                    break
            else:
                self.fail("Outbox never filled")
            a.send("/send eve still alive")
            c.expect(rb"\[alice\] still alive")
        finally:
            os.kill(b.pid, signal.SIGCONT)

    def test_schedule_limit(self):
        a = self.chat.spawn("alice")
        for i in range(256):
            a.send(f"/schedule absent 60 {i}")
            a.expect(b"Message scheduled.")
        a.send("/schedule me 1 overflow")
        a.expect(b"Error: schedule full")
        a.send("/send me works")
        a.expect(rb"\[alice\] works")

    def test_offline_backlog_exceeds_outbox(self):
        a = self.chat.spawn("alice")
        for i in range(90):
            a.send(f"/schedule bob 1 {i}")
            a.expect(b"Message scheduled.")
        time.sleep(1.05)
        b = self.chat.spawn("bob")
        for i in range(90):
            self.assertEqual(int(b.expect(rb"\[alice\] (\d+)\n")[1]), i)
        self.assert_quiet(b)

    def test_repeated_sessions(self):
        for _ in range(40):
            a = self.chat.spawn("alice")
            a.send("/exit")
            a.expect(b"Disconnected")
            self.chat.server.expect(b"Disconnected: alice")
            deadline = time.monotonic() + 2
            while time.monotonic() < deadline:
                try:
                    os.kill(a.pid, 0)
                except ProcessLookupError:
                    break
                time.sleep(0.005)
            else:
                self.fail("Client was not reaped")
            self.chat.terminals.remove(a)
            a.close()

    def test_shutdown(self):
        a = self.chat.spawn("alice")
        self.chat.process.terminate()
        self.assertEqual(self.chat.process.wait(timeout=5), 0)
        with self.assertRaises(ProcessLookupError):
            os.kill(a.pid, 0)


class ProtocolTests(unittest.TestCase):
    def test_client_replaced_with_symlink(self):
        terminal = Terminal()
        self.addCleanup(terminal.close)
        with tempfile.TemporaryDirectory() as directory:
            server = shutil.copy(BUILD / "server", directory)
            client = shutil.copy(BUILD / "client", directory)
            with subprocess.Popen([server], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=subprocess.STDOUT, bufsize=0) as process:
                stream = Stream(process.stdout.fileno())
                stream.expect(b"Commands: .*\n")
                os.rename(client, client + ".original")
                os.symlink(client + ".original", client)
                process.stdin.write(f"/spawn {terminal.path}\n".encode())
                stream.expect(b"Error: spawn:")
                process.communicate(b"/exit\n", timeout=5)
                self.assertEqual(process.returncode, 0)

    def test_server_on_path(self):
        with tempfile.TemporaryDirectory() as directory:
            env = dict(os.environ, PATH=str(BUILD) + os.pathsep + os.environ["PATH"])
            result = subprocess.run(["server"], cwd=directory, env=env, input=b"/exit\n",
                                    stdout=subprocess.PIPE, timeout=10, check=True)
            self.assertIn(b"Commands:", result.stdout)

    def test_maximum_line_batch_and_eof(self):
        rx, tx = os.pipe()
        incoming, outgoing = os.pipe()
        with subprocess.Popen([BUILD / "client", str(tx), str(incoming)],
                              pass_fds=(tx, incoming), stdin=subprocess.PIPE) as client:
            os.close(tx)
            os.close(incoming)
            try:
                data = b"\n" * 256 + b"x" * 768 + b"\n" * 1024
                client.stdin.write(data)
                client.stdin.close()
                expected = data + b"/exit\n"
                received = bytearray()
                while len(received) < len(expected):
                    self.assertTrue(select.select([rx], [], [], 5)[0])
                    chunk = os.read(rx, 4096)
                    self.assertTrue(chunk)
                    received.extend(chunk)
                self.assertEqual(received, expected)
            finally:
                os.close(outgoing)
                os.close(rx)
            self.assertEqual(client.wait(timeout=5), 0)

    def test_client_receives_while_request_pipe_is_full(self):
        rx, tx = os.pipe()
        incoming, outgoing = os.pipe()
        os.set_blocking(tx, False)
        try:
            while True:
                os.write(tx, b"x" * 4096)
        except BlockingIOError:
            pass
        os.set_blocking(tx, True)
        with subprocess.Popen([BUILD / "client", str(tx), str(incoming)],
                              pass_fds=(tx, incoming), stdin=subprocess.PIPE,
                              stdout=subprocess.PIPE, bufsize=0) as client:
            os.close(tx)
            os.close(incoming)
            try:
                client.stdin.write(b"alice\n")
                time.sleep(0.05)
                os.write(outgoing, b"incoming\n")
                Stream(client.stdout.fileno()).expect(b"incoming\n")
            finally:
                os.close(outgoing)
                os.close(rx)
            client.wait(timeout=5)

    def test_fragmented_and_coalesced_input(self):
        rx, tx = os.pipe()
        incoming, outgoing = os.pipe()
        with subprocess.Popen([BUILD / "client", str(tx), str(incoming)],
                              pass_fds=(tx, incoming), stdin=subprocess.PIPE,
                              stdout=subprocess.PIPE, bufsize=0) as client:
            os.close(tx)
            os.close(incoming)
            try:
                client.stdin.write(b"ali")
                client.stdin.write(b"ce\n/send me a\n/send me b\n/exit\n")
                Stream(rx).expect(b"alice\n/send me a\n/send me b\n/exit\n")
                os.write(outgoing, b"one\ntw")
                os.write(outgoing, b"o\n")
            finally:
                os.close(outgoing)
                os.close(rx)
            self.assertEqual(client.communicate(timeout=5)[0], b"one\ntwo\n")
            self.assertEqual(client.returncode, 0)
