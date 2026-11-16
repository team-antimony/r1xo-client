"""Logging UDP proxy between a game client and a game server, both on loopback.

    python tools\\dev\\udp_proxy.py [--listen 28970] [--server 127.0.0.1:28962] [--minutes 10] [--log file]

The client connects to --listen, every datagram is forwarded to the server and every answer forwarded back to the
client; each one is logged as a JSON line (direction, size, hex of the first bytes, printable text). Used to see what
the CoD Online 3.19 client and the QA r1-server say to each other at the connection handshake. One client at a time:
the first sender becomes the client.
"""
import argparse
import json
import socket
import threading
import time
from pathlib import Path


def text(data):
    return ''.join(chr(b) if 32 <= b < 127 else '.' for b in data)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--listen', type=int, default=28970)
    parser.add_argument('--server', default='127.0.0.1:28962')
    parser.add_argument('--minutes', type=float, default=10)
    parser.add_argument('--bytes', type=int, default=96, help='bytes of each datagram kept in the log')
    parser.add_argument('--log', type=Path, default=Path(__file__).resolve().parents[2] / 'build' / 'udp_proxy.jsonl')
    args = parser.parse_args()
    host, _, port = args.server.rpartition(':')
    server = (host, int(port))
    front = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    front.bind(('127.0.0.1', args.listen))
    back = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    back.bind(('127.0.0.1', 0))
    state = {'client': None}
    lock = threading.Lock()
    args.log.parent.mkdir(exist_ok=True)
    stream = args.log.open('a', encoding='utf-8')

    def log(direction, data):
        row = {'t': round(time.time(), 3), 'dir': direction, 'size': len(data), 'hex': data[:args.bytes].hex(),
               'text': text(data[:args.bytes])}
        with lock:
            stream.write(json.dumps(row) + '\n')
            stream.flush()

    def to_client():
        while True:
            data, _ = back.recvfrom(65535)
            log('server>client', data)
            if state['client']:
                front.sendto(data, state['client'])

    threading.Thread(target=to_client, daemon=True).start()
    print(f'proxy 127.0.0.1:{args.listen} -> {args.server}, log {args.log}', flush=True)
    front.settimeout(1.0)
    end = time.time() + args.minutes * 60
    while time.time() < end:
        try:
            data, addr = front.recvfrom(65535)
        except socket.timeout:
            continue
        state['client'] = addr
        log('client>server', data)
        back.sendto(data, server)


if __name__ == '__main__':
    main()
