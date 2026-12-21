"""Host-only power loss, bounded rotation, and slow writer integration."""
import http.client
import json
from pathlib import Path
import select
import socket
import sqlite3
import subprocess
import sys
import tempfile
import time
import unittest

sys.path.insert(0, "simulation/web")
from journal import initialize, Journal


class JournalTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.path = Path(tmp.name) / "events"
        initialize(self.path)
        self.log = Journal(self.path)
        self.addCleanup(self.log.db.close)

    def test_rotation(self):
        for i in range(500):
            self.log.append(6, i, i)
        cursor = self.log.page()["after"]
        self.log.db.execute("""CREATE TEMP TRIGGER fail BEFORE UPDATE ON state
                             BEGIN SELECT RAISE(ABORT,'injected'); END""")
        with self.assertRaises(sqlite3.IntegrityError):
            self.log.append(5, 10, 4)
        self.assertEqual(self.log.page()["lost"], 0)
        self.log.db.execute("DROP TRIGGER fail")
        # Kill the process after rotation SQL, before commit. Force dirty pages to disk.
        code = """
import os, sys
sys.path.insert(0, 'simulation/web')
from journal import Journal
j = Journal(sys.argv[1])
j.db.execute('PRAGMA cache_size=1')
j.db.create_function('cut', 0, lambda: os._exit(42))
j.db.execute('CREATE TEMP TRIGGER cut AFTER UPDATE ON state BEGIN SELECT cut(); END')
j.append(5, 10, 4)
"""
        self.assertEqual(subprocess.run([sys.executable, "-B", "-c", code, self.path]).returncode, 42)
        reboot = Journal(self.path)
        self.addCleanup(reboot.db.close)
        self.assertEqual(reboot.page()["events"][0]["id"], 1)
        self.assertEqual(reboot.append(5, 11, 4), 501)
        self.assertEqual(reboot.page()["lost"], 1)
        self.assertEqual(reboot.page(cursor)["events"][0]["id"], 21)
        reboot.append(8, 0)
        self.assertEqual(reboot.page(501)["events"][0]["kind"], "possible_interruption")
        self.assertEqual(reboot.state(), (502, 0))
        for args in [(-1,), (0, 0), (0, 21)]:
            with self.assertRaises(ValueError):
                reboot.page(*args)

    def test_corruption(self):
        for index, sql in enumerate(["UPDATE events SET ms=2", "DELETE FROM events",
                                     "UPDATE state SET version=2", "UPDATE state SET last=0"]):
            path = self.path.with_name(str(index))
            initialize(path)
            log = Journal(path)
            log.append(6, 1)
            with log.db:
                log.db.execute(sql)
            log.db.close()
            with self.assertRaises(ValueError):
                Journal(path)
            with self.assertRaises(FileExistsError):
                initialize(path)
        with self.assertRaises(sqlite3.OperationalError):
            Journal(self.path.parent / "missing")

    def test_full_socket(self):
        # Keep the writer open here to fill the exact kernel queue the simulator uses.
        reader, writer = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        with reader, writer:
            with socket.socket() as probe:
                probe.bind(("127.0.0.1", 0))
                port = probe.getsockname()[1]
            server = subprocess.Popen(["simulation/out/web-server", str(port), "web/index.html",
                                       str(writer.fileno())], pass_fds=(writer.fileno(),),
                                      stdout=subprocess.PIPE)
            self.addCleanup(server.stdout.close)
            self.addCleanup(server.wait, 5)
            self.addCleanup(server.terminate)
            reader.settimeout(2)
            self.assertTrue(reader.recv(128).startswith(b"8 "))
            # Exercise nonblocking telemetry with the peer no longer consuming.
            while True:
                try:
                    writer.send(b"x", socket.MSG_DONTWAIT)
                except BlockingIOError:
                    break
            conn = http.client.HTTPConnection("127.0.0.1", port, timeout=2)
            self.addCleanup(conn.close)
            conn.request("POST", "/api/v1/auth/login", json.dumps(dict(username="admin", password="vuon-demo")),
                         {"Content-Type": "application/json"})
            token = json.loads(conn.getresponse().read())["data"]["token"]
            for action in ("unlock", "stop"):
                conn.close()
                conn.request("POST", "/api/v1/system/" + action, headers={"Authorization": "Bearer " + token})
                result = conn.getresponse()
                self.assertEqual(result.status, 200)
                result.read()
            packet = reader.recv(128)
            while packet and not packet.startswith(b"10 "):
                packet = reader.recv(128)
            self.assertTrue(packet)

    def test_socket(self):
        with socket.socket() as probe:
            probe.bind(("127.0.0.1", 0))
            port = probe.getsockname()[1]
        server = subprocess.Popen([sys.executable, "simulation/web/journal.py", "serve",
                                   self.path, "--port", str(port)], stdout=subprocess.PIPE)
        self.addCleanup(server.stdout.close)
        self.addCleanup(server.wait, 5)
        self.addCleanup(server.terminate)
        self.assertTrue(select.select([server.stdout], [], [], 10)[0])
        self.assertTrue(server.stdout.readline().startswith(b"http://"))
        token = ""

        def request(path, body=None, expected=200, method="POST"):
            conn = http.client.HTTPConnection("127.0.0.1", port, timeout=2)
            try:
                headers = {"Content-Type": "application/json"}
                if token:
                    headers["Authorization"] = "Bearer " + token
                conn.request(method, "/api/v1/" + path, json.dumps(body) if body else None, headers)
                res = conn.getresponse()
                data = json.loads(res.read())
                self.assertEqual(res.status, expected, data.get("error"))
                return data["data"] if expected < 400 or expected == 409 else None
            finally:
                conn.close()

        request("system/unlock", expected=401)
        token = request("auth/login", dict(username="bame", password="vuon-demo"))["token"]
        request("system/unlock", expected=403)
        edit = dict(device_name="Vườn", config_revision=5)
        request("system/config", edit, 403, "PUT")
        token = request("auth/login", dict(username="admin", password="vuon-demo"))["token"]
        with self.log.db:
            self.log.db.execute("BEGIN IMMEDIATE")
            self.assertEqual(request("system/config", edit, method="PUT")["config_revision"], 6)
            self.assertEqual(request("system/config", edit, 409, "PUT")["config_revision"], 6)
            request("system/unlock")
            request("irrigation/start", dict(zone_id="zone_001", duration_sec=10), 202)
            request("system/stop")
            self.assertIn("locked", json.dumps(request("system/stop")))
        for _ in range(100):
            kinds = [e["kind"] for e in self.log.page()["events"]]
            if "finished" in kinds:
                break
            time.sleep(.02)
        for kind in ("boot", "config", "clock", "unlock", "start", "finished"):
            self.assertIn(kind, kinds)
        events = self.log.page()["events"]
        self.assertEqual([e["value"] for e in events if e["kind"] == "config"], [5, 6])
        self.assertEqual(kinds.count("unlock"), 1)
        count = self.log.state()
        time.sleep(.1)
        self.assertEqual(self.log.state(), count)
        self.assertNotIn(token.encode(), self.path.read_bytes())
        self.assertNotIn(b"vuon-demo", self.path.read_bytes())


unittest.main()
