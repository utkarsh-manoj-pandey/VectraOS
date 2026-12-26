#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""USB cameras: plugs a make-believe camera (fake_camera.py) into a virtual machine and lets a program inside count and check its pictures.

    python3 tests/camera.py [plain] [lossy] [bulk]        default: all three, side by side

plain: isochronous transfers, unplugging and plugging in; lossy: one packet in 100 is lost, and no damaged picture may arrive; bulk: cameras that use bulk transfers."""

import concurrent.futures, os, pathlib, re, subprocess, sys, tempfile, time
import fake_camera

R = pathlib.Path(__file__).resolve().parent.parent


def one(kind):
    with tempfile.TemporaryDirectory(prefix="camera-") as t:
        t = pathlib.Path(t)
        cam = fake_camera.Camera(f"{t}/cam", bulk=kind == "bulk", loss=0.01 if kind == "lossy" else 0.0)
        (t / "run.sh").write_text(
            f"cp /system/test/camera_guest /tmp/c; chmod +x /tmp/c; /tmp/c {dict(plain='30 pull', lossy='20 lossy', bulk='30')[kind]}\ndmesg | grep -i -e uvc: -e usb: -e xhci: -e panic\n"
        )
        vm = f"--qemu=-device --qemu=qemu-xhci --qemu=-chardev --qemu=socket,id=cam,path={t}/cam --qemu=-device --qemu=usb-redir,chardev=cam"
        p = subprocess.Popen(
            [
                sys.executable,
                R / "tools/guest.py",
                "--mem",
                "512",
                "--time",
                "90",
                "--log",
                t / "serial",
                "--vm",
                vm,
                t / "run.sh",
                R / "build/user/camera_guest",
            ],
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
        )
        seen = lambda: (t / "serial").read_text(errors="replace") if (t / "serial").exists() else ""
        while p.poll() is None and kind == "plain" and "PULL\n" not in seen().replace("\r", ""):
            time.sleep(0.05)
        if p.poll() is None and kind == "plain":
            time.sleep(0.4)
            cam.unplug()
            while p.poll() is None and "PLUG\n" not in seen().replace("\r", ""):
                time.sleep(0.05)
            cam.plug()
        out = p.communicate()[0]
        cam.stop = True
        return kind, p.returncode, out, cam.log


kinds = [k for k in sys.argv[1:] if k in ("plain", "lossy", "bulk")] or ["plain", "lossy", "bulk"]
subprocess.run(
    ["make", "-s", "-j6", "build/user/camera_guest", "build/system.img", "build/vectra.elf"], cwd=R, check=True
)
failed = 0
with concurrent.futures.ThreadPoolExecutor(int(os.environ.get("JOBS", 3))) as ex:
    for kind, code, out, log in ex.map(one, kinds):
        good, bad = len(re.findall(r"^ok ", out, re.M)), re.findall(r"^BAD .*", out, re.M)
        need = dict(plain=22, lossy=17, bulk=17)[kind]
        fine = not code and not bad and good == need and ("set 2 2 -20" in log) and ("set 1 2 1" in log)
        failed += not fine
        print(f"{kind}: {good} of {need} checks passed" + ("" if fine else f", {len(bad)} failed, exit {code}"))
        print(
            "\n".join(
                "   " + x
                for x in (
                    out.splitlines()
                    if not fine or os.environ.get("V")
                    else re.findall(r"^ok ((?:JPEG|YUYV).*)", out, re.M)
                )
            )
        )
        if not fine:
            print("   camera:", ", ".join(log[-20:]))
sys.exit(bool(failed))
