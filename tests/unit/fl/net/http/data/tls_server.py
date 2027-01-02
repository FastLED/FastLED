"""Offline TLS peers. Each listener binds an ephemeral loopback port."""
import datetime
import pathlib
import ipaddress
import socket
import ssl
import sys
import threading
import time

root = pathlib.Path(sys.argv[1])

def publish_ports(contents: str) -> None:
    pending = root / "ports.tmp"
    pending.write_text(contents, encoding="utf-8")
    pending.replace(root / "ports")

try:
    from cryptography import x509
    from cryptography.hazmat.primitives import hashes, serialization
    from cryptography.hazmat.primitives.asymmetric import ec, rsa
    from cryptography.x509.oid import NameOID
except ImportError as error:
    publish_ports(f"SKIP: TLS fixtures need cryptography: {error}\n")
    sys.exit(0)

now = datetime.datetime.now(datetime.timezone.utc)
key = rsa.generate_private_key(public_exponent=65537, key_size=2048)
name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "FastLED test CA")])
ca = (x509.CertificateBuilder().subject_name(name).issuer_name(name)
      .public_key(key.public_key()).serial_number(x509.random_serial_number())
      .not_valid_before(now - datetime.timedelta(days=2))
      .not_valid_after(now + datetime.timedelta(days=2))
      .add_extension(x509.BasicConstraints(ca=True, path_length=None), critical=True)
      .sign(key, hashes.SHA256()))
(root / "ca.pem").write_bytes(ca.public_bytes(serialization.Encoding.PEM))
# A system store with one unrelated CA, so the "untrusted" case stays fast.
other_key = ec.generate_private_key(ec.SECP256R1())
other_name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "FastLED unrelated CA")])
other_ca = (x509.CertificateBuilder().subject_name(other_name).issuer_name(other_name)
            .public_key(other_key.public_key()).serial_number(x509.random_serial_number())
            .not_valid_before(now - datetime.timedelta(days=2))
            .not_valid_after(now + datetime.timedelta(days=2))
            .add_extension(x509.BasicConstraints(ca=True, path_length=None), critical=True)
            .sign(other_key, hashes.SHA256()))
(root / "system.pem").write_bytes(other_ca.public_bytes(serialization.Encoding.PEM))
(root / "key.pem").write_bytes(key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.TraditionalOpenSSL, serialization.NoEncryption()))

modes = ["ows_length", "ows_chunked", "success", "untrusted", "expired", "wrong", "old", "truncated", "chunked", "slow", "dropped", "http", "redirect", "ip", "no_length", "bad_final", "missing", "symbol", "implicit", "head", "empty", "large_chunked"]
listeners: list[socket.socket] = []

def serve(listener: socket.socket, mode: str, context: ssl.SSLContext) -> None:
    connection, _ = listener.accept()
    connection.settimeout(15)
    try:
        if mode == "slow":
            connection.settimeout(5)
            first = connection.recv(5, socket.MSG_PEEK)
            if first and first[0] == 22:
                (root / "slow.hello").write_text("TLS ClientHello", encoding="utf-8")
            elif first:
                (root / "cleartext").write_text(repr(first), encoding="utf-8")
            time.sleep(3.5)
            return
        if mode in ("dropped", "missing", "symbol"):
            return
        if mode != "http":
            first = connection.recv(5, socket.MSG_PEEK)
            if first and first[0] != 22:
                (root / "cleartext").write_text(repr(first), encoding="utf-8")
            connection = context.wrap_socket(connection, server_side=True)
        connection.recv(16384)
        body = b"HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhello"
        if mode == "truncated":
            body = body[:-2]
        if mode == "chunked":
            body = b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n2\r\nhe\r\n3\r\nllo\r\n0\r\n\r\n"
        if mode == "ows_length":
            body = b"HTTP/1.1 200 OK\r\nContent-Length:\t5 \t\r\n\r\nhello"
        if mode == "ows_chunked":
            body = b"HTTP/1.1 200 OK\r\nTransfer-Encoding:\tchunked \t\r\n\r\n5\r\nhello\r\n0\r\n\r\n"
        if mode == "large_chunked":
            body = b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n200000\r\n" + b"x" * (2 * 1024 * 1024) + b"\r\n0\r\n\r\n"
        if mode == "no_length":
            body = b"HTTP/1.1 200 OK\r\n\r\nhello"
        if mode == "bad_final":
            body = b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n0\r\n"
        if mode == "head":
            body = b"HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\n"
        if mode == "empty":
            body = b"HTTP/1.1 204 No Content\r\n\r\n"
        if mode == "redirect":
            body = b"HTTP/1.1 302 Found\r\nLocation: http://localhost:1/\r\nContent-Length: 0\r\n\r\n"
        connection.sendall(body)
        # close() deliberately omits TLS close_notify.
    except (OSError, ssl.SSLError):
        pass
    finally:
        connection.close()

for mode in modes:
    subject = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "localhost")])
    cert = (x509.CertificateBuilder().subject_name(subject).issuer_name(name)
            .public_key(key.public_key()).serial_number(x509.random_serial_number())
            .not_valid_before(now - datetime.timedelta(days=2))
            .not_valid_after(now - datetime.timedelta(days=1) if mode == "expired" else now + datetime.timedelta(days=1))
            .add_extension(x509.SubjectAlternativeName([x509.DNSName("wrong.invalid" if mode == "wrong" else "localhost"), x509.IPAddress(ipaddress.ip_address("127.0.0.1"))]), critical=False)
            .sign(key, hashes.SHA256()))
    path = root / f"{mode}.pem"
    path.write_bytes(cert.public_bytes(serialization.Encoding.PEM))
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(path, root / "key.pem")
    def record_sni(connection: ssl.SSLSocket, server_name: str | None, context: ssl.SSLContext, scenario: str = mode) -> None:
        (root / f"{scenario}.sni").write_text(server_name or "", encoding="utf-8")
    ctx.set_servername_callback(record_sni)
    if mode == "old":
        ctx.minimum_version = ssl.TLSVersion.TLSv1_1
        ctx.maximum_version = ssl.TLSVersion.TLSv1_1
        ctx.set_ciphers("ALL:@SECLEVEL=0")
    sock = socket.socket()
    sock.bind(("127.0.0.1", 0))
    sock.listen(1)
    sock.settimeout(40)
    listeners.append(sock)
    threading.Thread(target=serve, args=(sock, mode, ctx), daemon=True).start()
publish_ports("READY\n" + "\n".join(str(s.getsockname()[1]) for s in listeners))
threading.Event().wait(60)
