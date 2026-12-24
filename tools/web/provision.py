#!/usr/bin/env python3
"""Makes the web demo's accounts ahead of time: boots KOS once on the
Mac's QEMU against the demo disk, answers the first-boot questions on the
serial port, and stops QEMU once KOS has opened the new user's shell.

In the browser, KOS runs on QEMU compiled to WebAssembly, where the first
boot's account setup takes the better part of a minute; done here it takes
about a second, and visitors start at the login screen instead.

Usage: provision.py <qemu> <kos.bin> <disk.img> <root password> <user> <password>
"""

import os
import select
import subprocess
import sys
import time


def main():
    qemu, bios, disk, root_pw, user, user_pw = sys.argv[1:7]
    proc = subprocess.Popen(
        [qemu, "-machine", "virt,secure=off,highmem=off", "-accel", "tcg", "-cpu", "max",
         "-smp", "2", "-m", "512M", "-bios", bios, "-global", "virtio-mmio.force-legacy=false",
         "-drive", f"file={disk},if=none,format=raw,id=hd0", "-device", "virtio-blk-device,drive=hd0",
         "-device", "virtio-rng-device", "-nic", "none", "-display", "none",
         "-serial", "stdio", "-monitor", "none"],
        stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    # The prompts, in order, and what to answer.
    script = [
        (b"new password for root: ", root_pw),
        (b"again: ", root_pw),
        (b"your user name: ", user),
        (f"new password for {user}: ".encode(), user_pw),
        (b"again: ", user_pw),
    ]
    out = b""
    start = time.time()
    try:
        while time.time() - start < 120:
            ready, _, _ = select.select([proc.stdout], [], [], 0.5)
            if not ready:
                continue
            data = os.read(proc.stdout.fileno(), 4096)
            if not data:
                break
            out += data
            if script and out.endswith(script[0][0]):
                prompt, answer = script.pop(0)
                print(f"provision: {prompt.decode().strip()} ...", flush=True)
                proc.stdin.write(answer.encode() + b"\r")
                proc.stdin.flush()
                out = b""
            elif not script and f"{user}@".encode() in out and out.rstrip().endswith(b">"):
                # Setup ends in the new user's shell. The disk cache writes
                # through, so the accounts are on disk by now.
                time.sleep(1)
                print(f"provision: accounts root and {user} made", flush=True)
                return 0
        sys.stderr.write("provision: KOS didn't finish its first-boot setup; last output:\n")
        sys.stderr.write(out[-500:].decode(errors="replace") + "\n")
        return 1
    finally:
        proc.kill()
        proc.wait()


if __name__ == "__main__":
    sys.exit(main())
