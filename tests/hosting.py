# Run from the repository root after building tests/hosting.cpp as out/hosting.exe.
import subprocess
import uuid

prefix = "Global\\BLACK-test-" + uuid.uuid4().hex
cmd = ["out/hosting.exe", prefix]
subprocess.run(cmd[:1], check=True)
hosts = []
try:
    for _ in range(4):
        host = subprocess.Popen(cmd + ["hold"], stdout=subprocess.PIPE)
        hosts.append(host)
        assert host.stdout.readline().strip() == b"READY"
    assert subprocess.run(cmd).returncode == 4
    hosts[2].kill()
    hosts[2].wait()
    subprocess.run(cmd, check=True)
    subprocess.run(cmd, check=True)
    print("PASS four simultaneous hosts, fifth blocked, crash and normal cleanup")
finally:
    for host in hosts:
        host.kill()
        host.wait()
