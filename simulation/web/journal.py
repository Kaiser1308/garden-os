"""Optional Linux host journal. Only numeric telemetry crosses the socket."""
import argparse
import json
import os
from pathlib import Path
import signal
import sys
import socket
import sqlite3
import subprocess
import zlib

CAP = 500
KINDS = ("finished", "fault", "unlock", "clear", "rearm", "start",
         "config", "clock", "boot", "possible_interruption", "dropped")


def checksum(*fields):
    return zlib.crc32(json.dumps(fields).encode())


def initialize(path):
    # Explicit creation only. Never truncate a damaged or unknown database.
    os.close(os.open(path, os.O_CREAT | os.O_EXCL | os.O_WRONLY, 0o600))
    db = sqlite3.connect(path)
    try:
        db.executescript("""
            BEGIN;
            CREATE TABLE events(id INTEGER PRIMARY KEY, kind INTEGER, ms INTEGER,
                                value INTEGER, status INTEGER, reason INTEGER, crc INTEGER);
            CREATE TABLE state(version INTEGER, last INTEGER, active INTEGER, crc INTEGER);
        """)
        db.execute("INSERT INTO state VALUES(1,0,0,?)", (checksum(1, 0, 0),))
        db.commit()
    finally:
        db.close()


def validate(kind, ms, value, status, reason):
    if not (0 <= kind < len(KINDS) and 0 <= ms <= 0xffffffff and
            0 <= value <= 0xffffffff and 0 <= status <= 255 and 0 <= reason <= 255):
        raise ValueError("invalid numeric event")


class Journal:
    def __init__(self, path):
        self.db = sqlite3.connect(Path(path).absolute().as_uri() + "?mode=rw", uri=True)
        try:
            self.db.execute("PRAGMA synchronous=FULL")
            with self.db:
                self.db.execute("BEGIN")
                if self.db.execute("PRAGMA integrity_check").fetchall() != [("ok",)]:
                    raise ValueError("database damaged")
                last, _ = self.state()
                expected = max(1, last - CAP + 1)
                for seq, *fields, crc in self.db.execute("SELECT * FROM events ORDER BY id"):
                    validate(*fields)
                    if seq != expected or crc != checksum(seq, *fields):
                        raise ValueError("damaged event")
                    expected += 1
                if expected != last + 1:
                    raise ValueError("missing events")
        except Exception:
            self.db.close()
            raise

    def state(self):
        (version, last, active, crc), = self.db.execute("SELECT * FROM state")
        if version != 1 or last < 0 or crc != checksum(version, last, active):
            raise ValueError("unsupported or damaged journal")
        return last, active

    def append(self, kind, ms, value=0, status=0, reason=0):
        validate(kind, ms, value, status, reason)
        with self.db:
            self.db.execute("BEGIN IMMEDIATE")
            last, active = self.state()
            if kind == 8 and active:
                kind, value, active = 9, active, 0
            elif kind == 5:
                active = value
            elif kind == 0 and active == value:
                active = 0
            seq = last + 1
            row = (seq, kind, ms, value, status, reason)
            self.db.execute("INSERT INTO events VALUES(?,?,?,?,?,?,?)", (*row, checksum(*row)))
            self.db.execute("DELETE FROM events WHERE id <= ?", (seq - CAP,))
            self.db.execute("UPDATE state SET last=?,active=?,crc=?",
                            (seq, active, checksum(1, seq, active)))
        return seq

    def page(self, after=0, limit=20):
        if not 0 <= after < 2**63 or not 1 <= limit <= 20:
            raise ValueError("invalid cursor or limit")
        with self.db:
            self.db.execute("BEGIN")
            last, _ = self.state()
            rows = []
            for seq, kind, ms, value, status, reason, crc in self.db.execute(
                    "SELECT * FROM events WHERE id > ? ORDER BY id LIMIT ?", (after, limit)):
                if crc != checksum(seq, kind, ms, value, status, reason):
                    raise ValueError("damaged event")
                rows.append(dict(id=seq, kind=KINDS[kind], ms=ms, value=value,
                                 status=status, reason=reason))
            return dict(events=rows, lost=max(0, last - CAP - after),
                        after=rows[-1]["id"] if rows else after)


def serve(journal, port):
    reader, writer = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
    with reader, writer:
        fd = writer.fileno()
        child = subprocess.Popen(["simulation/out/web-server", str(port), "web/index.html", str(fd)],
                                 pass_fds=(fd,))
        writer.close()
        try:
            while packet := reader.recv(128):
                journal.append(*map(int, packet.split()))
            if child.wait():
                raise RuntimeError("web server exited unsuccessfully")
        finally:
            if child.poll() is None:
                child.terminate()
                child.wait()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("command", choices=["init", "serve", "page"])
    parser.add_argument("path")
    parser.add_argument("--after", type=int, default=0)
    parser.add_argument("--port", type=int, default=8090)
    args = parser.parse_args()
    if args.command == "init":
        initialize(args.path)
    elif args.command == "page":
        print(json.dumps(Journal(args.path).page(args.after)))
    else:
        signal.signal(signal.SIGTERM, lambda *_: sys.exit(0))
        serve(Journal(args.path), args.port)
