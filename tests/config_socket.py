"""Run with python3 tests/config_socket.py from the repo root. Loopback, volatile storage."""
import http.client
import json
import select
import socket
import subprocess


def request(method, path, status, body=None, token=None):
    headers = {"Content-Type": "application/json"}
    if token:
        headers["Authorization"] = "Bearer " + token
    conn = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
    try:
        conn.request(method, "/api/v1/" + path, json.dumps(body) if body else None, headers)
        response = conn.getresponse()
        raw = response.read()
        assert len(raw) == int(response.getheader("Content-Length")) < 4096
        result = json.loads(raw)
        assert response.status == status, (response.status, result.get("error"))
        assert result["success"] == (status < 400)
        return result
    finally:
        conn.close()


with socket.socket() as probe:
    probe.bind(("127.0.0.1", 0))
    port = probe.getsockname()[1]

server = subprocess.Popen(["sh", "simulation/web/run.sh", str(port)], stdout=subprocess.PIPE)
try:
    assert select.select([server.stdout], [], [], 60)[0]
    assert server.stdout.readline().startswith(f"http://127.0.0.1:{port} ".encode())
    path = "system/config"
    edit = dict(device_name='Vườn "A"', config_revision=5)
    request("PUT", path, 401, edit)
    for user in ("bame", "admin"):
        token = request("POST", "auth/login", 200, dict(username=user, password="vuon-demo"))["data"]["token"]
        before = request("GET", path, 200, token=token)["data"]
        assert before["device_name"] == "Garden OS" and before["config_revision"] == 5
        if user == "bame":
            request("PUT", path, 403, edit, token)
            continue
        request("PUT", path, 422, dict(edit, gpio=25), token)
        after = request("PUT", path, 200, edit, token)["data"]
        assert after == dict(before, device_name=edit["device_name"], config_revision=6)
        assert request("PUT", path, 409, edit, token)["data"]["config_revision"] == 6
        assert request("GET", path, 200, token=token)["data"] == after
    print("PASS loopback system config, auth, immutable fields, revision conflict and bounded response")
finally:
    server.terminate()
    server.wait(timeout=5)
