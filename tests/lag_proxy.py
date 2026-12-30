"""Loopback only. Run alongside two BLACK_LOCAL_PAIR test pads with BLACK_TEST_LAG=1."""
import argparse
import heapq
import random
import select
import socket
import time
import struct

def run():
    parser = argparse.ArgumentParser()
    parser.add_argument("--rtt", type=float, default=200, help="round trip in ms")
    parser.add_argument("--jitter", type=float, default=0, help="plus/minus ms each way")
    parser.add_argument("--seat",type=int,choices=(2,3,4),default=2)
    parser.add_argument("--roster-only", action="store_true",
                        help="Drop host fight and death repair packets to exercise roster recovery")
    opts = parser.parse_args()
    offset = 2*(opts.seat-2)
    if not 0 <= opts.jitter <= opts.rtt/2:
        parser.error("jitter must be between zero and half the RTT")
    sockets = []
    for i in range(2):
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        sock.bind(("127.0.0.1", 34910 + offset + i))
        sockets.append(sock)
    rng = random.Random(482)
    pending = []
    jitter = random.Random(483)
    started = time.monotonic()
    report = started + 1
    # Seconds, packets, dropped, guest bytes, host bytes, bones, movement, clips
    totals = [0] * 7
    while time.monotonic() - started < 600:
        now = time.monotonic()
        while pending and pending[0][0] <= now:
            _, side, data = heapq.heappop(pending)
            sockets[1-side].sendto(data, ("127.0.0.1", 33910+offset+side))
        if now >= report:
            print(round(now-started), *totals, flush=True)
            report = now+1
        wait = max(0, pending[0][0]-now) if pending else .05
        for sock in select.select(sockets, [], [], min(wait, .05))[0]:
            try:
                data, addr = sock.recvfrom(2048)
            except ConnectionResetError:
                # The second game may still be starting or already closed.
                continue
            side = sockets.index(sock)
            if addr != ("127.0.0.1",33911+offset-side):
                continue
            totals[0] += 1
            totals[2+side] += len(data)
            if side == 1:
                tag = data[:4]
                if tag == b"BLK6" and len(data) >= 16:
                    size, fragment = struct.unpack_from("<HH", data, 10)
                    pos = 16 + (size+31)//32
                    tag = data[pos:pos+4] if fragment == 0 else b""
                if opts.roster_only and tag in (b"BLK7", b"2DUA"):
                    totals[1] += 1
                    continue
                for i, kind in enumerate((b"BLKB", b"BLK8", b"BLKA")):
                    if tag == kind:
                        totals[4+i] += 1
            if rng.random() < .05:
                totals[1] += 1
                continue
            delay = (opts.rtt/2 + jitter.uniform(-opts.jitter, opts.jitter))/1000
            heapq.heappush(pending, (time.monotonic()+delay, side, data))

if __name__ == "__main__":
    run()
