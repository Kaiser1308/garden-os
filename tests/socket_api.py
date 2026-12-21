"""Run with sh tests/socket.sh. Only the loopback test build understands fault files."""
import http.client
import json
import select
import socket
import subprocess
import sys
import tempfile
from contextlib import contextmanager
from pathlib import Path


@contextmanager
def boot():
    global port, token, server
    server = subprocess.Popen([sys.argv[1], '0', 'page'], cwd=root, stdout=subprocess.PIPE)
    try:
        assert select.select([server.stdout], [], [], 5)[0]
        port = int(server.stdout.readline().split()[0].split(b':')[-1])
        token = ''
        yield
    finally:
        server.terminate()
        server.wait(timeout=5)


def call(path, body=None, expected=200, method='POST', processed_id=None):
    conn = http.client.HTTPConnection('127.0.0.1', port, timeout=6)
    headers = {'Content-Type': 'application/json'}
    if token:
        headers['Authorization'] = 'Bearer ' + token
    conn.request(method, '/api/v1/' + path, json.dumps(body) if body else None, headers)
    response = conn.getresponse()
    result = json.load(response)
    conn.close()
    assert response.status == expected, (path, response.status, result.get('error'))
    if processed_id:
        assert result['data']['task_id'] == processed_id
    return result['data'] if expected < 400 else result['error']['code']


def login():
    global token
    token = call('auth/login', dict(username='admin', password='vuon-demo'))['token']
    return call('system/status', method='GET')['boot_id']


def reader():
    sock = socket.create_connection(('127.0.0.1', port), timeout=5)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1024)
    sock.sendall(b'GET / HTTP/1.1\r\n\r\n')
    assert sock.recv(12, socket.MSG_WAITALL) == b'HTTP/1.1 200'
    return sock


zone = dict(zone_id='zone_001')
start = 'irrigation/start'
manual = dict(zone, duration_sec=10, request_id='manual')
with tempfile.TemporaryDirectory() as folder:
    root = Path(folder)
    with boot():
        first = login()
        call('system/unlock')
        schedule = call('automations', dict(zone, time='06:05', days='135',
                                            duration_sec=10, enabled=True), 201)
        path = 'automations/' + schedule['id']
        delete = path + '?schedule_revision=' + str(schedule['schedule_revision'])
        run = path + '/run'
        for route, body in [(start, manual), (run, dict(request_id='run'))]:
            (root / 'fail-budget').touch()
            failed = call(route, body, 202)
            (root / 'fail-budget').unlink()
            assert failed['status'] == 'failed' and call(route, body, 202) == failed
        for _ in range(17):
            assert call(start, dict(zone, duration_sec=2), 202)['status'] == 'running'
            call('irrigation/stop', zone)
        assert call(start, manual, 409) == 'REQUEST_ALREADY_PROCESSED'
        assert call(run, dict(request_id='run'), 409) == 'REQUEST_ALREADY_PROCESSED'
        assert call(run, dict(request_id='manual'), 409) == 'REQUEST_ID_CONFLICT'
        active = call(run, dict(request_id='active'), 202)
        (root / 'tear').touch()
        assert call(delete, expected=500, method='DELETE') == 'STORAGE_ERROR'
        (root / 'tear').unlink()
        assert call(path, method='GET')['id'] == schedule['id']
        replay = call(run, dict(request_id='active'), 202)
        assert replay['task_id'] == active['task_id'] and replay['status'] == 'cancelled'
        old = token
    with boot():
        token = old
        call(start, manual, 401)
        assert login() != first
        assert call('system/status', method='GET')['active_task'] is None
        call(start, manual, 409)
        assert call(path, method='GET')['id'] == schedule['id']
        call(delete, method='DELETE')
        call('system/unlock')
        assert call(start, manual, 202)['status'] == 'running'  # fresh boot, fresh command
    with boot():
        login()
        call(path, expected=404, method='GET')
        assert call('system/status', method='GET')['active_task'] is None
        call('system/unlock')
        with socket.create_connection(('127.0.0.1', port), timeout=5) as sock:
            sock.sendall(b'POST /api/v1/irrigation/start HTTP/1.1\r\nContent-Type: application/json\r\n')
            sock.sendall(b'Authorization: Bearer ' + token.encode() + b'\r\nContent-Length: 99\r\n\r\n{')
            assert sock.recv(12, socket.MSG_WAITALL) == b'HTTP/1.1 408'
        (root / 'page').write_bytes(b'x' * (8 * 1024 * 1024))
        assert call(start, dict(zone, duration_sec=1), 202)['status'] == 'running'
        assert select.select([server.stdout], [], [], 2)[0]
        assert b' ON ' in server.stdout.readline()
        with reader():
            assert select.select([server.stdout], [], [], 2.5)[0]
            assert b' OFF' in server.stdout.readline()
            call('system/stop')  # single slot released even though the reader stays connected
        with reader():
            pass  # disconnect mid-response
        assert call('system/status', method='GET')['active_task'] is None
print('PASS loopback HTTP replay, torn DELETE, reboot, slow upload/reader and reconnect')


def replay_window(automation):
    global token
    writes = root / 'writes'

    def ledger():
        return writes.read_bytes() if writes.exists() else b''

    def replay(key, expected, status):
        before = ledger()
        processed = None
        if status == 'REQUEST_ALREADY_PROCESSED':
            processed = 'task_001' if key == 'failed' else 'task_002'
        result = call(route, dict(payload, request_id=key), expected, processed_id=processed)
        assert (result['status'] if expected == 202 else result) == status
        assert ledger() == before
        return result

    with boot():
        first = login()
        call('system/unlock')
        route, payload = start, dict(zone, duration_sec=30)
        if automation:
            schedule = call('automations', dict(zone, time='06:05', days='135',
                                                duration_sec=30, enabled=True), 201)
            route, payload = 'automations/' + schedule['id'] + '/run', {}
        (root / 'full').touch()
        replay('failed', 409, 'QUEUE_FULL')
        (root / 'full').unlink()
        (root / 'fail-budget').touch()
        failed = call(route, dict(payload, request_id='failed'), 202)
        (root / 'fail-budget').unlink()
        assert failed['task_id'] == 'task_001' and replay('failed', 202, 'failed') == failed
        original = dict(payload, request_id='original')
        assert call(route, original, 202)['task_id'] == 'task_002'
        assert replay('original', 202, 'running')['task_id'] == 'task_002'
        assert ledger().splitlines() == [b'30', b'30']  # failed save and one debit
        call('irrigation/stop', zone)
        assert replay('original', 202, 'cancelled')['task_id'] == 'task_002'
        for i in range(16):
            assert call(route, payload, 202)['status'] == 'running'
            call('irrigation/stop', zone)
            if i == 14:
                replay('original', 202, 'cancelled')
        replay('failed', 409, 'REQUEST_ALREADY_PROCESSED')
        replay('original', 409, 'REQUEST_ALREADY_PROCESSED')
        before = ledger()
        if automation:
            conflict = call(start, dict(zone, duration_sec=30, request_id='original'), 409)
        else:
            conflict = call(start, dict(original, duration_sec=31), 409)
        assert conflict == 'REQUEST_ID_CONFLICT' and ledger() == before
        for i in range(8):
            if i == 7:
                replay('original', 409, 'REQUEST_ALREADY_PROCESSED')
            assert call(route, dict(payload, request_id=str(i)), 202)['status'] == 'running'
            call('irrigation/stop', zone)
        assert call(route, original, 202)['task_id'] == 'task_027'
        old = token
    assert server.stdout.read().count(b' ON ') == 26
    before = ledger()
    with boot():
        token = old
        call(route, original, 401)
        assert login() != first
        assert call('system/status', method='GET')['active_task'] is None
        call(route, original, 409)
        assert ledger() == before
        call('system/unlock')
        assert call(route, original, 202)['status'] == 'running'
        assert ledger() == before + b'30\n'
    assert server.stdout.read().count(b' ON ') == 1
    print('PASS loopback replay boundaries', route)


for automation in (False, True):
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder)
        replay_window(automation)
