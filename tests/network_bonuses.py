"""TLS-вход, UDP-привязка, повторы ввода и возврат на TCP.
Запуск: python tests/network_bonuses.py SERVER CERTIFICATE PRIVATE_KEY
"""
import os
import pathlib
import socket
import ssl
import sys
import tempfile
import time
from integration import Peer, start, stop, frame


def run(server, certificate, private_key):
    with socket.socket() as probe:
        probe.bind(('127.0.0.1', 0))
        tls_port = probe.getsockname()[1]
    os.environ.update(PAINT_TLS_CERT=certificate, PAINT_TLS_KEY=private_key,
                      PAINT_TLS_PORT=str(tls_port))
    with tempfile.TemporaryDirectory() as directory:
        process, port = start(server, pathlib.Path(directory) / 'scores.db')
        peers = []
        try:
            context = ssl.create_default_context(cafile=certificate)
            secure = context.wrap_socket(socket.create_connection(('127.0.0.1', tls_port)),
                                         server_hostname='localhost')
            a = Peer(port)
            a.sock.close()
            a.sock = secure
            peers.append(a)
            a.send('REGISTER 1 "NetworkUser" "network-password"')
            a.until('WELCOME')
            b = Peer(port)
            peers.append(b)
            # Гость пытается занять имя только что созданного аккаунта.
            # После отказа то же соединение можно использовать с другим именем.
            b.send('HELLO 1 "NetworkUser"')
            assert b.until('ERROR')['code'] == 'AUTH'
            b.send('HELLO 1 "Guest"')
            b.until('WELCOME')
            a.send('CREATE_ROOM')
            room = a.until('ROOM_STATE')['room_id']
            b.send(f'JOIN_ROOM {room}')
            b.until('ROOM_STATE')
            a.send('READY 1')
            b.send('READY 1')
            a.until('MATCH_START')
            b.until('MATCH_START')
            offer = a.until('UDP_OFFER')
            with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as udp:
                udp.connect(('127.0.0.1', offer['port']))
                udp.settimeout(0.25)
                prefix = f"UDP {offer['token']} "
                # На чужой токен сервер не должен отвечать. Только после таймаута
                # повторяем привязку с токеном из UDP_OFFER.
                udp.send(b'UDP invalid BIND')
                try:
                    udp.recv(4096)
                    raise AssertionError('Invalid token accepted')
                except socket.timeout:
                    pass
                udp.send((prefix + 'BIND').encode())
                assert udp.recv(4096).decode() == prefix + 'READY'
                a.send('UDP_ON')
                # Имитируем потерю подтверждения и повторяем ввод с прежним номером.
                udp.send((prefix + 'INPUT 1 right').encode())
                udp.send((prefix + 'INPUT 1 right').encode())
                received = []
                deadline = time.monotonic() + 0.5
                while time.monotonic() < deadline:
                    try:
                        received.append(udp.recv(4096).decode())
                    except socket.timeout:
                        pass
                assert prefix + 'ACK 1' in received
                assert any(s.startswith(prefix + 'MATCH_DELTA ') for s in received)
                # После отключения UDP ждём по TCP и полный снимок, и следующую дельту.
                # Так проверяем, что обычные обновления тоже вернулись на TCP.
                a.send('UDP_OFF')
                a.send('INPUT 2 stop')
                a.send('SYNC')
                a.until('MATCH_SNAPSHOT')
                a.until('MATCH_DELTA')
            a.until('MATCH_RESULT')
            a.close()
            peers.remove(a)
            secure = context.wrap_socket(socket.create_connection(('127.0.0.1', tls_port)),
                                         server_hostname='localhost')
            secure.sendall(frame('LOGIN 1 "NetworkUser" "network-password"'))
            reader = Peer(port)
            reader.sock.close()
            reader.sock = secure
            peers.append(reader)
            reader.until('WELCOME')
            print('TLS and UDP scenarios passed')
        finally:
            for peer in peers:
                peer.close()
            stop(process)


if __name__ == '__main__':
    run(*(str(pathlib.Path(arg).resolve()) for arg in sys.argv[1:4]))
