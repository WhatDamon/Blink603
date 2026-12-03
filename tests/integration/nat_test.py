"""Run the isolated POSIX NAT backend tests with python3 tests/integration/nat_test.py."""

import argparse
from contextlib import contextmanager
import ctypes
import errno
import os
from pathlib import Path
import platform
import shlex
import socket
import struct
import subprocess
import tempfile
import time


ROOT = Path(__file__).resolve().parents[2]
LOOPBACK = "127.0.0.1"
GUEST = socket.inet_aton("10.0.2.15")
GATEWAY = socket.inet_aton("10.0.2.2")
DNS = socket.inet_aton("10.0.2.3")
BROADCAST = b"\xff" * 6
ZERO_IP = b"\0" * 4
MAC = bytes.fromhex("025254001234")
XID = 0x82314965


def pkg_config(*args):
    return subprocess.check_output(["pkg-config", *args, "slirp"], text=True).strip()


def build(directory, with_slirp):
    output = Path(directory) / ("nat.so" if with_slirp else "nat_stub.so")
    command = shlex.split(os.environ.get("CC", "cc"))
    if platform.system() == "Darwin":
        # ctypes loads the fixture into this Python process, including under Rosetta.
        command += ["-arch", platform.machine()]
    command += ["-shared", "-fPIC", "-std=c11", "-Wall", "-Wextra", "-Werror"]
    if with_slirp:
        command += ["-DBEBOX_HAVE_SLIRP=1", "-I", pkg_config("--variable=includedir")]
        command += shlex.split(pkg_config("--cflags"))
    command += [str(ROOT / "src/platform/net_nat.c"), "-o", str(output)]
    if with_slirp:
        command += shlex.split(pkg_config("--libs"))
    subprocess.run(command, check=True)
    lib = ctypes.CDLL(str(output), use_errno=True)
    lib.plat_net_nat_validate_forwards.argtypes = [ctypes.c_char_p]
    lib.plat_net_nat_validate_forwards.restype = ctypes.c_int
    lib.plat_net_nat_open.argtypes = [ctypes.c_char_p]
    lib.plat_net_nat_open.restype = ctypes.c_void_p
    lib.plat_net_nat_close.argtypes = [ctypes.c_void_p]
    lib.plat_net_nat_close.restype = None
    for operation in (lib.plat_net_nat_send, lib.plat_net_nat_recv):
        operation.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t]
        operation.restype = ctypes.c_int
    return lib


def test_validation(lib):
    max_rules = b",".join(f"tcp:{port}:22".encode() for port in range(2000, 2032))
    for valid in (None, b"", b" \t", b"2222:22", b"tcp:2222:22, udp:2222:53",
                  b"tcp:127.0.0.1:2222:65535", b"udp:0.0.0.0:65535:1", max_rules):
        assert lib.plat_net_nat_validate_forwards(valid) == 0, valid
    for bad in (b"tcp", b"icmp:2222:22", b"tcp::2222:22", b"tcp:2222:22:",
                b"tcp:2222:", b"tcp:22x:53", b"tcp:0:22", b"tcp:22:0",
                b"tcp:65536:22", b"tcp:999999999999:22", b"tcp:+2222:22",
                b"tcp:-1:22", b"tcp:127.0.0.256:2222:22", b"tcp:localhost:2222:22",
                b"tcp:2222:22,", b",udp:5353:53", b"2222:22,,5353:53",
                b"tcp:2222:22,tcp:127.0.0.1:2222:23",
                b"udp:0.0.0.0:5353:53,udp:5353:54", max_rules + b",2032:22"):
        assert lib.plat_net_nat_validate_forwards(bad) == -1, bad
        assert ctypes.get_errno() == errno.EINVAL, bad
        assert not lib.plat_net_nat_open(bad), bad
        assert ctypes.get_errno() == errno.EINVAL, bad


def checksum(data):
    if len(data) % 2:
        data += b"\0"
    total = sum(struct.unpack(f"!{len(data) // 2}H", data))
    while total >> 16:
        total = (total & 0xffff) + (total >> 16)
    return 0xffff ^ total


def ethernet(dest, eth_type, payload):
    return dest + MAC + struct.pack("!H", eth_type) + payload


def ipv4(dest_mac, src, dst, protocol, payload):
    header = struct.pack("!BBHHHBBH4s4s", 0x45, 0, 20 + len(payload), 0, 0,
                         64, protocol, 0, src, dst)
    header = header[:10] + struct.pack("!H", checksum(header)) + header[12:]
    return ethernet(dest_mac, 0x0800, header + payload)


def udp(dest_mac, src, dst, sport, dport, payload):
    header = struct.pack("!4H", sport, dport, 8 + len(payload), 0)
    return ipv4(dest_mac, src, dst, 17, header + payload)


def tcp(dest_mac, dst, sport, dport, seq, ack, flags, payload=b""):
    header = struct.pack("!HHIIBBHHH", sport, dport, seq, ack, 0x50, flags, 32768, 0, 0)
    pseudo = struct.pack("!4s4sxBH", GUEST, dst, 6, len(header) + len(payload))
    header = header[:16] + struct.pack("!H", checksum(pseudo + header + payload)) + header[18:]
    return ipv4(dest_mac, GUEST, dst, 6, header + payload)


def dhcp(kind, extra=b""):
    bootp = bytearray(236)
    struct.pack_into("!BBBBIHH", bootp, 0, 1, 1, 6, 0, XID, 0, 0x8000)
    bootp[28:34] = MAC
    options = b"\x63\x82\x53\x63\x35\x01" + bytes([kind]) + extra + b"\xff"
    return udp(BROADCAST, ZERO_IP, b"\xff" * 4, 68, 67, bytes(bootp) + options)


def arp(dest_mac, op, target_ip):
    target_mac = b"\0" * 6 if op == 1 else dest_mac
    payload = struct.pack("!HHBBH", 1, 0x0800, 6, 4, op)
    return ethernet(dest_mac, 0x0806, payload + MAC + GUEST + target_mac + target_ip)


def ip_payload(frame, protocol):
    if frame and frame[12:14] == b"\x08\x00" and frame[23] == protocol:
        header_len = (frame[14] & 0xf) * 4
        packet_len = struct.unpack_from("!H", frame, 16)[0]
        return frame[26:30], frame[30:34], frame[14 + header_len:14 + packet_len]
    return None


def dhcp_options(reply):
    assert reply[236:240] == b"\x63\x82\x53\x63"
    options = {}
    i = 240
    while i < len(reply):
        code = reply[i]
        i += 1
        if code == 255:
            break
        if code != 0:
            size = reply[i]
            options[code] = reply[i + 1:i + 1 + size]
            i += 1 + size
    return options


class Guest:
    def __init__(self, lib, handle):
        self.lib = lib
        self.handle = handle

    def send(self, frame):
        assert self.lib.plat_net_nat_send(self.handle, frame, len(frame)) == len(frame)

    def recv(self):
        buf = ctypes.create_string_buffer(1600)
        count = self.lib.plat_net_nat_recv(self.handle, buf, len(buf))
        assert count >= 0, ctypes.get_errno()
        return buf.raw[:count]

    def wait(self, label, select):
        deadline = time.monotonic() + 3
        while time.monotonic() < deadline:
            frame = self.recv()
            if (frame[12:14] == b"\x08\x06" and frame[20:22] == b"\0\x01"
                    and frame[38:42] == GUEST):
                self.send(arp(frame[6:12], 2, frame[28:32]))
            result = select(frame)
            if result is not None:
                return result
            if not frame:
                time.sleep(0.001)
        raise AssertionError(f"timed out waiting for {label}")

    def wait_udp(self, port):
        def select(frame):
            packet = ip_payload(frame, 17)
            if packet and struct.unpack_from("!H", packet[2], 2)[0] == port:
                return packet
            return None

        return self.wait(f"UDP destination port {port}", select)

    def wait_tcp(self, port, match):
        def select(frame):
            packet = ip_payload(frame, 6)
            if packet and struct.unpack_from("!H", packet[2], 2)[0] == port and match(packet[2]):
                return packet
            return None

        return self.wait(f"TCP destination port {port}", select)


@contextmanager
def guest(lib, rules):
    handle = lib.plat_net_nat_open(rules)
    assert handle, ctypes.get_errno()
    try:
        yield Guest(lib, handle)
    finally:
        lib.plat_net_nat_close(handle)


def verify_dhcp(client, kind):
    source, _, segment = client.wait_udp(68)
    assert source == GATEWAY and struct.unpack_from("!H", segment)[0] == 67
    reply = segment[8:]
    assert reply[0] == 2 and struct.unpack_from("!I", reply, 4)[0] == XID
    assert reply[16:20] == GUEST and reply[28:34] == MAC
    options = dhcp_options(reply)
    assert options[53] == bytes([kind])
    assert options[54] == GATEWAY
    assert options[1] == socket.inet_aton("255.255.255.0")
    assert options[3] == GATEWAY and options[6] == DNS


def configure_guest(client):
    client.send(dhcp(1))
    verify_dhcp(client, 2)
    client.send(dhcp(3, b"\x32\x04" + GUEST + b"\x36\x04" + GATEWAY))
    verify_dhcp(client, 5)
    client.send(arp(BROADCAST, 1, GATEWAY))
    response = client.wait("ARP reply", lambda f: f if f[20:22] == b"\0\x02" else None)
    assert response[:6] == MAC and response[28:32] == GATEWAY
    return response[6:12]


def test_outbound_udp(client, router_mac):
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as server:
        server.bind((LOOPBACK, 0))
        server.settimeout(3)
        port = server.getsockname()[1]
        client.send(udp(router_mac, GUEST, GATEWAY, 40000, port, b"guest request"))
        message, peer = server.recvfrom(256)
        assert message == b"guest request" and peer[0] == LOOPBACK
        server.sendto(b"host reply", peer)
        source, dest, segment = client.wait_udp(40000)
        assert source == GATEWAY and dest == GUEST and segment[8:] == b"host reply"


def test_forward_udp(client, router_mac, host_port):
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as host:
        host.settimeout(3)
        host.sendto(b"host datagram", (LOOPBACK, host_port))
        source, dest, segment = client.wait_udp(41000)
        source_port = struct.unpack_from("!H", segment)[0]
        assert dest == GUEST and segment[8:] == b"host datagram"
        client.send(udp(router_mac, GUEST, source, 41000, source_port, b"guest datagram"))
        data, address = host.recvfrom(256)
        assert data == b"guest datagram" and address == (LOOPBACK, host_port)


def test_forward_tcp(client, router_mac, host_port):
    with socket.create_connection((LOOPBACK, host_port), timeout=3) as host:
        source, dest, segment = client.wait_tcp(42000, lambda s: s[13] & 2)
        source_port, _, peer_seq = struct.unpack_from("!HHI", segment)
        assert dest == GUEST and segment[13] & 0x12 == 2
        seq = 6000
        ack = (peer_seq + 1) & 0xffffffff
        client.send(tcp(router_mac, source, 42000, source_port, seq, ack, 0x12))
        client.wait_tcp(42000, lambda s: s[13] & 0x12 == 0x10)
        host.sendall(b"host stream")
        _, _, segment = client.wait_tcp(42000, lambda s: len(s) > (s[12] >> 4) * 4)
        payload = segment[(segment[12] >> 4) * 4:]
        assert payload == b"host stream"
        ack = (ack + len(payload)) & 0xffffffff
        client.send(tcp(router_mac, source, 42000, source_port, seq + 1, ack,
                        0x18, b"guest stream"))
        received = bytearray()
        while len(received) < len(b"guest stream"):
            chunk = host.recv(256)
            assert chunk
            received.extend(chunk)
        assert received == b"guest stream"


def free_port(kind):
    with socket.socket(socket.AF_INET, kind) as probe:
        probe.bind((LOOPBACK, 0))
        return probe.getsockname()[1]


def test_partial_open_cleanup(lib):
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as blocker:
        blocker.bind((LOOPBACK, 0))
        blocker.listen(1)
        port = free_port(socket.SOCK_STREAM)
        single = f"tcp:{port}:22"
        assert not lib.plat_net_nat_open(f"{single},tcp:{blocker.getsockname()[1]}:22".encode())
        assert ctypes.get_errno() == errno.EADDRINUSE
        # The first listener from the failed open must already have closed.
        with guest(lib, single.encode()):
            pass
        with guest(lib, single.encode()):
            pass


def test_queue(client):
    request = arp(BROADCAST, 1, GATEWAY)
    for _ in range(256):
        client.send(request)
    # A short buffer drops a whole frame. Subsequent receives still work.
    buf = ctypes.create_string_buffer(1)
    assert client.lib.plat_net_nat_recv(client.handle, buf, 1) == -1
    assert ctypes.get_errno() == errno.EMSGSIZE
    count = 1
    while client.recv():
        count += 1
        assert count < 256
    assert 1 < count < 256


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--no-slirp", action="store_true", help="run only the stub tests")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="blink603-nat-") as directory:
        stub = build(directory, with_slirp=False)
        test_validation(stub)
        assert not stub.plat_net_nat_open(None)
        assert ctypes.get_errno() == errno.ENOTSUP
        stub.plat_net_nat_close(None)
        print("NAT stub and forward validation passed", flush=True)
        if args.no_slirp:
            return

        lib = build(directory, with_slirp=True)
        test_validation(lib)
        test_partial_open_cleanup(lib)
        udp_port = free_port(socket.SOCK_DGRAM)
        tcp_port = free_port(socket.SOCK_STREAM)
        with guest(lib, f"udp:127.0.0.1:{udp_port}:41000,tcp:{tcp_port}:42000".encode()) as client:
            assert not client.recv()
            router_mac = configure_guest(client)
            test_outbound_udp(client, router_mac)
            test_forward_udp(client, router_mac, udp_port)
            test_forward_tcp(client, router_mac, tcp_port)
            test_queue(client)
        print("NAT DHCP, outbound UDP, UDP/TCP forwards, and queue/cleanup passed")


if __name__ == "__main__":
    main()
