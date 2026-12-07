#!/usr/bin/env python3
"""Run against the compiled XML/loopback iiOD fixture. Python standard library only."""
import binascii
import contextlib
import errno
import hashlib
import socket
import struct
import subprocess
import sys
import time
import unittest


def crc(data):
    return struct.pack("<I", binascii.crc32(data))


def request(readers=(1, 6, 8), sweeps=2, spool=4194304):
    plan = bytearray(struct.pack(
        "<4sHHQQIIII32s", b"P60Q", 1, 72, 111, 222, len(readers), sweeps,
        spool, 1200000, hashlib.sha256(bytes(readers)).digest()))
    for i, reader in enumerate(readers):
        profile = bytes([i + 1]) * 16
        dwell = [1200000, 6000000, 2220000][i % 3]
        plan += struct.pack("<IIIIQ", 2, reader, dwell, int(reader == 8),
                            1341810376 + i * 250000) + crc(profile) + profile
    return plan + crc(plan)


@contextlib.contextmanager
def server(scenario):
    with subprocess.Popen([BINARY, scenario], stdout=subprocess.PIPE) as process:
        try:
            port = int(process.stdout.readline())
            with socket.create_connection(("127.0.0.1", port), timeout=3) as sock:
                with sock.makefile("rwb", buffering=0) as stream:
                    stream.fixture_port = port
                    yield stream
        finally:
            process.terminate()


def exchange(stream, command, plan=None):
    command = command.encode()
    if plan is None:
        stream.write(command + b"\n")
    else:
        stream.write(command + b" " + str(len(plan)).encode() + b"\n" + plan)
    length = int(stream.readline())
    if length <= 0:
        return length
    data = bytearray()
    while len(data) < length:
        piece = stream.read(length - len(data))
        if not piece:
            raise EOFError("truncated response")
        data += piece
    return data


CREDENTIAL = "111 222 066c944de479226988247f73d3268311"


def run(stream, plan):
    assert exchange(stream, "PROC60CLAIM " + CREDENTIAL) == 0
    result = exchange(stream, "PROC60RUN", plan)
    assert exchange(stream, "PROC60IDLE " + CREDENTIAL) == 0
    assert exchange(stream, "PROC60RELEASE " + CREDENTIAL) == 0
    return result


def records(data):
    items = []
    while data:
        magic, version, kind, size, session, generation = struct.unpack_from("<4sBBHQQ", data)
        assert (magic, version, session, generation) == (b"P60R", 1, 111, 222)
        assert size == {1: 156, 2: 148, 3: 156, 4: 116, 5: 116, 6: 128, 7: 92}[kind]
        row, data = data[:size], data[size:]
        assert crc(row[:-4]) == row[-4:]
        items.append((kind, row))
    return items


class Transport(unittest.TestCase):
    def test_order_and_counters(self):
        with server("normal") as stream:
            cap = exchange(stream, "PROC60CAPS")
            self.assertEqual(struct.unpack_from("<4sHH5I", cap),
                             (b"P60C", 1, 32, 60000000, 15, 48, 256, 4194304))
            self.assertEqual(crc(cap[:-4]), cap[-4:])
            geom = exchange(stream, "PROC60GEOM")
            self.assertEqual(struct.unpack_from("<4sHH7I", geom),
                             (b"P60G", 1, 40, 0x53434e31, 0x10001, 1, 255, 255, 255, 255))
            self.assertEqual(crc(geom[:-4]), geom[-4:])
            plan = request()
            self.assertEqual(exchange(stream, "PROC60CHECK", plan), 0)
            rows = records(run(stream, plan))
            self.assertEqual([kind for kind, row in rows], [1] + [2, 3, 2, 4, 5, 2, 6] * 2 + [7])
            caps, end = rows[0][1], rows[-1][1]
            self.assertEqual(caps[40:72], plan[40:72])
            self.assertEqual(struct.unpack_from("<4Q", end, 24), (6, 8, 0, 0))
            self.assertEqual(struct.unpack_from("<iI", end, 80), (0, 1))
            next_visit = 0
            for kind, row in rows[1:-1]:
                if kind == 2:
                    visit, slot = struct.unpack_from("<QI", row, 24)
                    self.assertEqual((visit, slot), (next_visit, next_visit % 3))
                    next_visit += 1
                    requested, actual, load, loaded, recall, locked, arm, covered, stop = struct.unpack_from("<9Q", row, 48)
                    self.assertEqual(actual, requested + 1)
                    self.assertTrue(load <= loaded <= recall <= locked <= arm - 1200000)
                    self.assertTrue(arm > 2**32)
                    self.assertEqual(stop - arm, [1200000, 6000000, 2220000][slot])
                    self.assertEqual(covered, stop)
                else:
                    first, last, event = struct.unpack_from("<3Q", row, 40)
                    self.assertTrue(arm <= first <= event < last <= stop)
                    if kind in (4, 5):
                        self.assertEqual(struct.unpack_from("<HH", row, 104),
                                         (0x61, 0x7fff) if kind == 4 else (0xbeef, 0xffff))

    def test_authenticated_fence_and_competing_hosts(self):
        with server("slow") as owner, socket.create_connection(
                ("127.0.0.1", owner.fixture_port), timeout=3) as other:
            with other.makefile("rwb", buffering=0) as peer:
                plan = request((1,), sweeps=3)
                self.assertEqual(exchange(peer, "PROC60RUN", plan), -errno.EACCES)
                self.assertEqual(exchange(owner, "PROC60CLAIM " + CREDENTIAL), 0)
                self.assertEqual(exchange(peer, "PROC60CLAIM " + CREDENTIAL), -errno.EBUSY)
                self.assertEqual(exchange(peer, "PROC60RUN", plan), -errno.EACCES)
                self.assertEqual(exchange(peer, "PROC60IDLE " + CREDENTIAL[:-1] + "2"), -errno.ESTALE)
                self.assertEqual(exchange(peer, "PROC60RELEASE " + CREDENTIAL), -errno.EPERM)
                self.assertEqual(exchange(peer, "PROC60IDLE " + CREDENTIAL), 0)
                self.assertEqual(exchange(owner, "PROC60RUN", plan), -errno.EACCES)
                self.assertEqual(exchange(peer, "PROC60RELEASE " + CREDENTIAL), 0)
                self.assertEqual(exchange(owner, "PROC60CLAIM " + CREDENTIAL), 0)
                owner.write(f"PROC60RUN {len(plan)}\n".encode() + plan)
                time.sleep(.07)
                self.assertEqual(exchange(peer, "PROC60IDLE " + CREDENTIAL), -errno.EINPROGRESS)
                owner.close()  # Discard response. No rerun is permitted.
                for _ in range(100):
                    status = exchange(peer, "PROC60IDLE " + CREDENTIAL)
                    if status != -errno.EINPROGRESS:
                        break
                    time.sleep(.02)
                self.assertEqual(status, 0)
                self.assertEqual(exchange(peer, "PROC60RELEASE " + CREDENTIAL), 0)
                self.assertEqual(exchange(peer, "PROC60IDLE " + CREDENTIAL), -errno.ESTALE)

    def test_bounded_plans(self):
        with server("normal") as stream:
            for count, sweeps in [(1, 1), (21, 1), (48, 5), (1, 256)]:
                plan = request((1,) * count, sweeps=sweeps)
                self.assertEqual(exchange(stream, "PROC60CHECK", plan), 0)
                rows = records(run(stream, plan))
                self.assertEqual(struct.unpack_from("<QQ", rows[-1][1], 24), (count*sweeps, count*sweeps))
            for plan, error in [(request((), 1), errno.EMSGSIZE), (request((1,)*48, 6), errno.EINVAL),
                                (request((3,)), errno.EOPNOTSUPP), (request(spool=280), errno.ENOSPC)]:
                self.assertEqual(exchange(stream, "PROC60CHECK", plan), -error)
                self.assertEqual(run(stream, plan), -error)
            placeholder = request((1,))
            placeholder[96:100] = crc(bytes(16))
            placeholder[100:116] = bytes(16)
            placeholder[-4:] = crc(placeholder[:-4])
            self.assertEqual(exchange(stream, "PROC60CHECK", placeholder), 0)
            self.assertEqual(run(stream, placeholder), -errno.EINVAL)
            corrupt = request()
            corrupt[91] ^= 8
            self.assertEqual(run(stream, corrupt), -errno.EBADMSG)

    def test_short_and_failed_coverage(self):
        for scenario, expected in [
                ("normal", (1, 0, 1, 0, -errno.ENOSPC, 1)),
                ("full", (1, 1, 2, 1, 0, 1)), ("empty", (1, 0, 0, 0, 0, 1)),
                ("recall-fault", (2, 1, 0, 0, -errno.ETIMEDOUT, 1)),
                ("bad-row", (1, 0, 1, 0, -errno.EPROTO, 1)),
                ("restore-fault", (1, 1, 0, 0, -errno.EIO, 0))]:
            with self.subTest(scenario=scenario), server(scenario) as stream:
                plan = request((1,), sweeps=2 if scenario == "recall-fault" else 1,
                               spool=396 if scenario == "normal" else 4194304)
                rows = records(run(stream, plan))
                end = rows[-1][1]
                self.assertEqual(struct.unpack_from("<4Q", end, 24) + struct.unpack_from("<iI", end, 80), expected)
                if scenario == "full":
                    self.assertEqual(struct.unpack_from("<I", rows[1][1], 44)[0] & 20, 20)
                if scenario == "recall-fault":
                    self.assertEqual(struct.unpack_from("<I", rows[-2][1], 44)[0], 0)


if __name__ == "__main__":
    BINARY = sys.argv.pop(1)
    unittest.main()
