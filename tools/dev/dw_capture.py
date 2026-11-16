"""Log-only listener for a Demonware client's loopback traffic: what does it connect to, and what does it send first?

Binds TCP and UDP ports on 127.0.0.1, accepts, logs the peer and the first bytes (hex plus a TLS ClientHello summary
when it is one) and closes. It never answers, so the client just sees its connection dropped. Used to see what the
CoD Online 3.19 client sends before r1-mod's backend (backend\\local_auth) learns to answer it.

    python tools\\dev\\dw_capture.py [--tcp 8443 3075] [--udp 3075 3076 8000] [--minutes 20] [--log file]

A port that is already taken (the QA backend holds 443 and 3074) is reported and skipped.

With --tls-cert <pem with key> --tls-port <port ...> those TCP ports finish a TLS handshake (TLS 1.0 and up, the
old ciphers the 3.19 client offers) and the HTTP request behind it is logged: headers and body. The reply is a bare
400, so the client still ends at its error. The certificate must be one the client trusts (its cacert.pem); a client
that rejects it shows up as a handshake error.
"""
import argparse
import json
import socket
import ssl
import struct
import threading
import time
from pathlib import Path

lock = threading.Lock()
logfile = None
tls_context = None
tls_ports = ()


def log(kind, **fields):
    row = json.dumps({'t': round(time.time(), 3), 'event': kind, **fields}, ensure_ascii=True)
    with lock:
        print(row, flush=True)
        if logfile:
            with open(logfile, 'a', encoding='utf-8') as stream:
                stream.write(row + '\n')


def client_hello(data):
    """TLS record version, hello version, server name and cipher count of a ClientHello, else None."""
    try:
        if len(data) < 48 or data[0] != 0x16 or data[5] != 0x01:
            return None
        info = {'record_version': f'{data[1]}.{data[2]}', 'hello_version': f'{data[9]}.{data[10]}'}
        pos = 11 + 32
        pos += 1 + data[pos]                      # session id
        ciphers = struct.unpack_from('>H', data, pos)[0]
        info['cipher_suites'] = [f'{c:04x}' for c in struct.unpack_from(f'>{ciphers // 2}H', data, pos + 2)][:40]
        pos += 2 + ciphers
        pos += 1 + data[pos]                      # compression
        if pos + 2 <= len(data):
            end = pos + 2 + struct.unpack_from('>H', data, pos)[0]
            pos += 2
            while pos + 4 <= min(end, len(data)):
                kind, size = struct.unpack_from('>HH', data, pos)
                if kind == 0 and pos + 9 <= len(data):
                    info['server_name'] = data[pos + 9:pos + 4 + size].decode('ascii', 'replace')
                pos += 4 + size
        return info
    except (struct.error, IndexError):
        return None


def http_request(conn, peer, port):
    """Read one HTTP request from a TLS connection, log it, answer 400."""
    data = b''
    try:
        while b'\r\n\r\n' not in data and len(data) < 65536:
            chunk = conn.recv(4096)
            if not chunk:
                break
            data += chunk
        head, _, body = data.partition(b'\r\n\r\n')
        length = 0
        for line in head.split(b'\r\n')[1:]:
            name, _, value = line.partition(b':')
            if name.strip().lower() == b'content-length':
                length = int(value.strip() or 0)
        while len(body) < min(length, 65536):
            chunk = conn.recv(4096)
            if not chunk:
                break
            body += chunk
        log('http_request', port=port, peer=peer, head=head.decode('latin-1'), body_size=len(body),
            body=body.decode('utf-8', 'replace'), body_hex=body[:64].hex())
        conn.sendall(b'HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\nConnection: close\r\n\r\n')
    except (OSError, ValueError) as exc:
        log('http_error', port=port, peer=peer, error=str(exc), got=len(data))
    conn.close()


def tcp_conn(conn, peer, port):
    conn.settimeout(8)
    if port in tls_ports:
        try:
            conn = tls_context.wrap_socket(conn, server_side=True)
        except (ssl.SSLError, OSError) as exc:
            log('tls_handshake_failed', port=port, peer=peer, error=str(exc))
            conn.close()
            return
        log('tls_handshake_ok', port=port, peer=peer, version=conn.version(), cipher=conn.cipher()[0])
        return http_request(conn, peer, port)
    chunks = []
    try:
        while sum(map(len, chunks)) < 4096:
            data = conn.recv(4096)
            if not data:
                break
            chunks.append(data)
            if len(chunks) >= 1 and (client_hello(chunks[0]) or sum(map(len, chunks)) >= 64):
                break
    except OSError as exc:
        log('tcp_error', port=port, peer=peer, error=str(exc))
    data = b''.join(chunks)
    log('tcp_data', port=port, peer=peer, size=len(data), tls=client_hello(data), head=data[:256].hex(),
        text=''.join(chr(b) if 32 <= b < 127 else '.' for b in data[:256]))
    conn.close()


def tcp_server(port):
    try:
        sock = socket.socket()
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        sock.bind(('127.0.0.1', port))
        sock.listen(16)
    except OSError as exc:
        log('tcp_unavailable', port=port, error=str(exc))
        return
    log('tcp_listening', port=port)
    while True:
        conn, peer = sock.accept()
        log('tcp_connect', port=port, peer=f'{peer[0]}:{peer[1]}')
        threading.Thread(target=tcp_conn, args=(conn, f'{peer[0]}:{peer[1]}', port), daemon=True).start()


def udp_server(port):
    try:
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        sock.bind(('127.0.0.1', port))
    except OSError as exc:
        log('udp_unavailable', port=port, error=str(exc))
        return
    log('udp_listening', port=port)
    while True:
        try:
            data, peer = sock.recvfrom(4096)
        except OSError:
            continue
        log('udp_data', port=port, peer=f'{peer[0]}:{peer[1]}', size=len(data), head=data[:128].hex())


def main():
    global logfile
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--tcp', type=int, nargs='*', default=[8443, 3075])
    parser.add_argument('--udp', type=int, nargs='*', default=[3075, 3076, 8000])
    parser.add_argument('--tls-cert', type=Path, help='PEM with certificate and key for --tls-port')
    parser.add_argument('--tls-port', type=int, nargs='*', default=[])
    parser.add_argument('--minutes', type=float, default=20)
    parser.add_argument('--log', type=Path, default=Path(__file__).resolve().parents[2] / 'build' / 'dw_capture.jsonl')
    args = parser.parse_args()
    logfile = args.log
    global tls_context, tls_ports
    if args.tls_cert:
        tls_context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        tls_context.minimum_version = ssl.TLSVersion.TLSv1
        tls_context.set_ciphers('ALL:@SECLEVEL=0')
        tls_context.load_cert_chain(str(args.tls_cert))
        tls_ports = tuple(args.tls_port)
    for port in args.tcp:
        threading.Thread(target=tcp_server, args=(port,), daemon=True).start()
    for port in args.udp:
        threading.Thread(target=udp_server, args=(port,), daemon=True).start()
    time.sleep(args.minutes * 60)
    log('done')


if __name__ == '__main__':
    main()
