"""Проверки настоящего TCP-сервера без графики и сторонних модулей Python."""
import shlex
import os
import secrets
import pathlib
import socket
import struct
import subprocess
import sys
import tempfile
import time

FIXTURES = {}
for line in (pathlib.Path(__file__).parent / 'fixtures/exchange.txt').read_text(encoding='utf-8').splitlines():
    if line and not line.startswith('#'):
        name, message = line.split(' = ', 1)
        FIXTURES[name] = message


def quote(text):
    return '"' + str(text).replace('\\', '\\\\').replace('"', '\\"') + '"'


def frame(value):
    if isinstance(value, dict):
        fields = [str(value['type'])]
        for key, item in value.items():
            if key == 'type':
                continue
            fields.append(quote(item) if key == 'name' else
                          '1' if item is True else '0' if item is False else str(item))
        value = ' '.join(fields)
    body = value.encode('utf-8')
    return struct.pack('!I', len(body)) + body


def parse(text):
    words = iter(shlex.split(text))
    word = lambda: next(words)
    number = lambda: int(word())
    kind = word()
    result = {'type': kind}
    def players():
        return [dict(id=number(), name=word(), color=number(), x=number(), y=number(), score=number())
                for _ in range(2)]
    if kind == 'WELCOME':
        result.update(version=number(), player_id=number())
    elif kind == 'UDP_OFFER':
        result.update(room_id=number(), match_id=word(), port=number(), token=word())
    elif kind == 'ACHIEVEMENT':
        result['name'] = word()
    elif kind == 'ROOM_LIST':
        result['rooms'] = [dict(room_id=number(), players=number(), status=word()) for _ in range(number())]
    elif kind == 'ROOM_STATE':
        result.update(room_id=number(), status='waiting')
        result['players'] = [dict(id=number(), name=word(), ready=bool(number())) for _ in range(number())]
    elif kind == 'ROOM_LEFT':
        result['room_id'] = number()
    elif kind in ('MATCH_START', 'MATCH_SNAPSHOT'):
        result.update(room_id=number(), match_id=word(), tick=number(), remaining_ms=number(),
                      width=number(), height=number(), tick_ms=number())
        result['board'] = [int(c) for c in word()]
        result['players'] = players()
    elif kind == 'MATCH_DELTA':
        result.update(room_id=number(), match_id=word(), tick=number(), remaining_ms=number())
        result['cells'] = [dict(x=number(), y=number(), color=number()) for _ in range(number())]
        result['players'] = players()
    elif kind == 'MATCH_RESULT':
        result.update(room_id=number(), match_id=word(), tick=number(), reason=word(),
                      winner=number() or None, ranked=bool(number()))
        result['players'] = players()
    elif kind == 'TOP_SCORES_RESULT':
        result['scores'] = [dict(name=word(), score=number(), match_id=word(), achieved_at=word())
                            for _ in range(number())]
    elif kind == 'ERROR':
        result.update(code=word(), message=word())
    else:
        raise AssertionError('Unknown server message: ' + text)
    assert list(words) == [], text
    return result


class Peer:
    def __init__(self, port, name=None):
        self.sock = socket.create_connection(('127.0.0.1', port), timeout=3)
        self.sock.settimeout(4)
        self.seen = []
        if name:
            self.send(type='HELLO', version=1, name=name)
            self.id = self.until('WELCOME')['player_id']

    def send(self, message=None, **value):
        self.sock.sendall(frame(message if message is not None else value))

    # Читаем ровно запрошенное число байтов, чтобы при разборе заголовка
    # не забрать часть тела сообщения.
    def exact(self, count):
        data = bytearray()
        while len(data) < count:
            part = self.sock.recv(count - len(data))
            if not part:
                raise EOFError('Server closed connection')
            data.extend(part)
        return data

    def read(self):
        length, = struct.unpack('!I', self.exact(4))
        assert 0 < length <= 65536
        value = parse(self.exact(length).decode('utf-8'))
        self.seen.append(value)
        return value

    def until(self, kind):
        for _ in range(1000):
            value = self.read()
            if value['type'] == kind:
                return value
            assert value['type'] != 'ERROR', value
        raise AssertionError('Too many unexpected messages')

    def error(self, code, message=None, **command):
        self.send(message, **command)
        assert self.until('ERROR')['code'] == code

    def close(self):
        self.sock.close()


def start(binary, scores_file):
    with socket.socket() as probe:
        probe.bind(('127.0.0.1', 0))
        port = probe.getsockname()[1]
    # После перезапуска серверу понадобится тот же ключ для чтения рейтинга.
    key = pathlib.Path(str(scores_file) + '.key')
    if not key.exists():
        key.write_bytes(secrets.token_bytes(32))
    environment = dict(os.environ, PAINT_DB_KEY_FILE=str(key))
    process = subprocess.Popen([binary, str(port), '127.0.0.1', str(scores_file), '1800'], env=environment,
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    line = process.stdout.readline()
    if not line.startswith('Listening on '):
        raise AssertionError((line, process.communicate(timeout=3)))
    return process, port


def stop(process):
    # Windows завершает процесс через TerminateProcess с кодом 1.
    # Если сервер сам аварийно завершился раньше, это остаётся ошибкой проверки.
    if process.poll() is not None:
        raise AssertionError(('Server exited unexpectedly', process.communicate()))
    process.terminate()
    out, err = process.communicate(timeout=5)
    assert process.returncode in (0, 1), (out, err)


def begin(a, b):
    a.send(message=FIXTURES['create_room'])
    room = a.until('ROOM_STATE')['room_id']
    b.send(type='JOIN_ROOM', room_id=room)
    b.until('ROOM_STATE')
    a.send(message=FIXTURES['ready'])
    b.send(message=FIXTURES['ready'])
    first = a.until('MATCH_START')
    assert first == b.until('MATCH_START')
    assert first['board'] == [0] * 300
    return room, first


def run(server, console):
    with tempfile.TemporaryDirectory() as directory:
        scores_file = pathlib.Path(directory) / 'scores.txt'
        process, port = start(server, scores_file)
        peers = []
        def peer(name=None):
            result = Peer(port, name)
            peers.append(result)
            return result
        try:
            # Проверяем команды до HELLO, дробление и объединение кадров, а также UTF-8.
            p = peer()
            p.error('BAD_STATE', type='LIST_ROOMS')
            p.error('VERSION', type='HELLO', version=2, name='test')
            p.error('BAD_REQUEST', type='HELLO', version=1.5, name='test')
            data = frame('HELLO 1 "Никита"')
            for byte in data:
                p.sock.sendall(bytes([byte]))
            assert p.until('WELCOME')['version'] == 1
            p.sock.sendall(frame(FIXTURES['list_rooms']) + frame({'type': 'TOP_SCORES'}))
            assert p.until('ROOM_LIST')['rooms'] == []
            assert p.until('TOP_SCORES_RESULT')['scores'] == []
            p.error('BAD_STATE', message=FIXTURES['hello'])
            p.error('UNKNOWN_TYPE', type='UNKNOWN')
            p.error('BAD_REQUEST', message='LIST_ROOMS extra')
            p.error('BAD_STATE', message=FIXTURES['input'])
            p.error('ROOM_NOT_FOUND', type='JOIN_ROOM', room_id=12345)

            a, b, c, d, observer = [peer(n) for n in ('A', 'B', 'C', 'D', 'Observer')]
            # До старта можно покинуть комнату и затем присоединиться к другой.
            a.send(type='CREATE_ROOM')
            room = a.until('ROOM_STATE')['room_id']
            b.send(type='JOIN_ROOM', room_id=room); b.until('ROOM_STATE')
            observer.error('ROOM_FULL', type='JOIN_ROOM', room_id=room)
            a.send(type='READY', ready=True)
            b.send(type='LEAVE_ROOM'); b.until('ROOM_LEFT')
            a.until('ROOM_STATE')  # уведомление о двух игроках ещё может находиться в очереди
            a.send(type='LEAVE_ROOM'); a.until('ROOM_LEFT')
            room1, state = begin(a, b)
            room2, _ = begin(c, d)
            a.error('BAD_REQUEST', type='INPUT', seq=-1, direction='up')
            a.error('BAD_REQUEST', type='INPUT', seq=1, direction='diagonal')
            a.send(message=FIXTURES['input'])
            a.send(type='INPUT', seq=0, direction='left')  # устаревший ввод не должен заменить движение вправо
            b.send(type='INPUT', seq=1, direction='left')
            d.close()
            aborted = c.until('MATCH_RESULT')
            assert aborted['reason'] == 'disconnect' and not aborted['ranked']
            assert aborted['room_id'] == room2
            observer.error('ROOM_PLAYING', type='JOIN_ROOM', room_id=room1)
            a.send(type='SYNC')
            snapshot = a.until('MATCH_SNAPSHOT')
            assert snapshot['match_id'] == state['match_id'] and len(snapshot['board']) == 300
            result = a.until('MATCH_RESULT')
            assert result == b.until('MATCH_RESULT')
            assert result['ranked'] and result['reason'] == 'timeout'
            assert result['players'][0]['x'] > 0
            assert result['tick'] == 17
            deltas = [v for v in a.seen if v['type'] == 'MATCH_DELTA' and v['room_id'] == room1]
            assert deltas == [v for v in b.seen if v['type'] == 'MATCH_DELTA' and v['room_id'] == room1]
            # Восстанавливаем поле по изменениям с начала матча. Сравниваем его
            # со снимком именно на том тике, когда сервер обработал SYNC.
            board = state['board'][:]
            for tick, delta in enumerate(deltas, 1):
                assert delta['tick'] == tick
                for cell in delta['cells']:
                    board[cell['y'] * 20 + cell['x']] = cell['color']
                for player in delta['players']:
                    assert board.count(player['color']) == player['score']
                if delta['tick'] == snapshot['tick']:
                    assert board == snapshot['board']
            observer.send(type='TOP_SCORES')
            top = observer.until('TOP_SCORES_RESULT')['scores']
            assert len(top) == 2 and top[0]['score'] >= top[1]['score']
            # Явный выход прерывает только текущий матч и не меняет рейтинг.
            begin(c, observer)
            c.send(type='LEAVE_ROOM')
            assert c.until('MATCH_RESULT')['reason'] == 'leave'
            c.until('ROOM_LEFT')
            assert observer.until('MATCH_RESULT')['ranked'] is False
            c.send(type='TOP_SCORES')
            assert c.until('TOP_SCORES_RESULT')['scores'] == top

            # Неверный кадр закрывает только отправившее его соединение.
            for raw in (struct.pack('!I', 65537), b'\0\0\0\0'):
                bad = peer(); bad.sock.sendall(raw)
                assert bad.sock.recv(1) == b''
            # Неполный кадр имеет таймаут. Остальные матчи в это время продолжаются.
            stalled = peer('Stalled'); stalled.sock.sendall(b'\0')
            room3, _ = begin(a, b)
            assert a.until('MATCH_RESULT')['room_id'] == room3
            b.until('MATCH_RESULT')
            stalled.sock.settimeout(12)
            assert stalled.sock.recv(1) == b''
            # Клиент, который не читает ответы, не должен блокировать остальных и таймер.
            slow = peer('Slow')
            slow.sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1024)
            slow.sock.sendall(frame({'type': 'TOP_SCORES'}) * 1000)
            room4, _ = begin(a, b)
            assert a.until('MATCH_RESULT')['room_id'] == room4
            b.until('MATCH_RESULT')

            # Если ответы поместились в системный буфер, закрытие не требуется.
            # Выше проверено главное: медленный получатель не задержал другой матч.
            slow.close()

            # Проверяем собранную консольную программу на настоящем сервере.
            with tempfile.TemporaryFile(mode='w+') as log:
                cli = subprocess.Popen([console, '127.0.0.1', str(port)], stdin=subprocess.PIPE,
                                       stdout=log, stderr=subprocess.PIPE, text=True)
                try:
                    cli.stdin.write('hello Console\ntop\n'); cli.stdin.flush()
                    deadline = time.monotonic() + 3
                    text = ''
                    while time.monotonic() < deadline:
                        log.seek(0); text = log.read()
                        if 'TOP_SCORES_RESULT' in text:
                            break
                        time.sleep(0.02)
                    assert 'WELCOME' in text and 'TOP_SCORES_RESULT' in text, text
                    cli.communicate('quit\n', timeout=3)
                    assert cli.returncode == 0
                finally:
                    if cli.poll() is None:
                        cli.kill(); cli.communicate()
            observer.send(type='TOP_SCORES')
            persisted = observer.until('TOP_SCORES_RESULT')['scores']
            for item in peers:
                item.close()
            stop(process)
            process, port = start(server, scores_file)
            again = peer('After restart')
            again.send(type='TOP_SCORES')
            assert again.until('TOP_SCORES_RESULT')['scores'] == persisted
            print('TCP checks passed: framing, validation, rooms, isolated matches, deltas, timeouts, file persistence, console')
        finally:
            for item in peers:
                item.close()
            if process.poll() is None:
                stop(process)


if __name__ == '__main__':
    run(str(pathlib.Path(sys.argv[1]).resolve()), str(pathlib.Path(sys.argv[2]).resolve()))
