#!/usr/bin/env python3
"""Start a built mfj998-station without a tuner and talk to it.

    station_smoke.py <mfj998-station>

Checks that --help returns, that a public address is refused, that the program
listens and says hello, and that a wrong access code is refused."""
import json
import os
import socket
import subprocess
import sys
import tempfile
import time

exe = os.path.abspath(sys.argv[1])
PORT = 19981


def run(*args):
    p = subprocess.run([exe, *args], stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=20)
    print(p.stdout, p.stderr)
    return p


assert run("--help").returncode == 0
with tempfile.TemporaryDirectory() as folder:
    config = os.path.join(folder, "station.json")
    base = ["--config", config, "--serial", "COM99", "--port", str(PORT)]
    assert run(*base, "--listen", "8.8.8.8").returncode == 1
    log = open(os.path.join(folder, "out.txt"), "w+")
    station = subprocess.Popen([exe, *base, "--listen", "127.0.0.1"], stdin=subprocess.DEVNULL, stdout=log, stderr=log)
    try:
        for _ in range(40):
            try:
                link = socket.create_connection(("127.0.0.1", PORT), timeout=5)
                break
            except OSError:
                assert station.poll() is None, "the station stopped"
                time.sleep(0.25)
        else:
            raise SystemExit("the station does not listen")
        lines = link.makefile("rw", encoding="utf-8", newline="\n")
        hello = json.loads(lines.readline())
        print("hello:", hello)
        assert hello["t"] == "hello"
        lines.write(json.dumps({"t": "auth", "nonce": "00" * 16, "proof": "00" * 32}) + "\n")
        lines.flush()
        answer = json.loads(lines.readline())
        print("wrong code:", answer)
        assert answer["t"] == "denied"
        link.close()
        assert station.poll() is None, "the station stopped"
    finally:
        station.kill()
        station.wait()
        log.seek(0)
        print(log.read())
        log.close()
print("STATION SMOKE: PASSED")
