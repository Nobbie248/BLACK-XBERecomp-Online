"""Validate isolated Naszran Town co-op stress logs."""
from pathlib import Path
import re
import sys

def check(path, host):
    data = Path(path).read_text(errors='replace').rsplit('mission reset ', 1)[-1]
    if not re.search(r'^pool check 64 [0-9a-f]+ 61 67 0 0$', data, re.M):
        raise SystemExit(f'{path} did not reach 67 active soldiers')
    ticks = re.findall(r'^native AI per tick ([0-9a-f]{16})$', data, re.M)
    counts = [bin(int(t, 16)).count('1') for t in ticks]
    minimum = 64 if host else 62
    if sum(n >= minimum for n in counts) < 3:
        raise SystemExit(f'{path} insufficient AI updates, peak {max(counts, default=0)}')
    if not host and 'ally brain skipped' not in data:
        raise SystemExit('Guest did not report skipping host ally')
    turns = re.findall(r'^AI turn (\d+)/(\d+) due ([0-9a-f]{16})$', data, re.M)
    if not turns or any(int(n) != 18 or int(t) >= 18 for t,n,_ in turns):
        raise SystemExit(f'{path} invalid decision rotation or work on a skipped frame')
    # The two engine turns must stay clear. At full capacity each NPC turn
    # should serve the same slot in all four banks exactly once per cycle.
    full = longest = 0
    previous = None
    for t, _, mask in turns:
        t, mask = int(t), int(mask, 16)
        expected = 0x0001000100010001 << t if t < 16 else 0
        if mask & ~expected:
            raise SystemExit(f'{path} wrong group on turn {t}: {mask:016x}')
        if previous is not None and t != (previous + 1) % 18:
            raise SystemExit(f'{path} turn jumped from {previous} to {t}')
        previous = t
        full = full + 1 if mask == expected else 0
        longest = max(longest, full)
    if host and longest < 18 * 3:
        raise SystemExit(f'{path} missing three consecutive full decision rotations')
    print(f'PASS {path} reached 67 actors and {max(counts)} native AI updates per sampled tick at peak')
    if host:
        print(f'PASS {longest // 18} consecutive full rotations of all 64 NPC decision slots')

if __name__ == '__main__':
    if len(sys.argv) != 3:
        raise SystemExit('Usage: brain_capacity.py host.log guest.log')
    check(sys.argv[1], True)
    check(sys.argv[2], False)
