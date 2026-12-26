#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compares the kernel's crypto with hashlib, the 'cryptography' package and OpenSSL, on random inputs of many lengths."""

import hashlib, os, pathlib, random, struct, subprocess, sys
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
from cryptography.hazmat.primitives.kdf.argon2 import Argon2id

R = pathlib.Path(__file__).resolve().parent.parent
exe = R / "build/host/crypto_host"
exe.parent.mkdir(parents=True, exist_ok=True)
subprocess.run(
    [
        "gcc",
        "-O1",
        "-w",
        "-no-pie",
        "-I",
        R / "kernel/include",
        "-o",
        exe,
        R / "tests/crypto_host.c",
        R / "build/kernel/crypto/crypto.c.o",
        R / "build/kernel/crypto/aesni.c.o",
    ],
    check=True,
)
p = subprocess.Popen([exe], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)


def ask(*a):
    p.stdin.write(" ".join(x.hex() or "-" if isinstance(x, bytes) else str(x) for x in a) + "\n")
    p.stdin.flush()
    return p.stdout.readline().strip()


n = bad = 0


def check(name, got, want):
    global n, bad
    n += 1
    if got != want.hex():
        bad += 1
        print("MISMATCH", name, got[:32], want.hex()[:32])


rb = os.urandom
for i in range(400):
    d = rb(random.choice([0, 1, 55, 56, 63, 64, 65, 127, 128, 129, 255, 256, 257, random.randrange(5000)]))
    check("sha256", ask("sha256", d), hashlib.sha256(d).digest())
    o = random.randrange(1, 65)
    k = rb(random.choice([0, 1, 32, 64]))
    check("blake2b", ask("blake2b", o, d, k), hashlib.blake2b(d, digest_size=o, key=k).digest())
    k, nonce, ctr = rb(32), rb(8), random.randrange(1 << 32)
    e = Cipher(algorithms.ChaCha20(k, struct.pack("<Q", ctr) + nonce), None).encryptor()
    check("chacha20", ask("chacha", k, ctr, nonce), e.update(bytes(64)))
    k = rb(64)
    u = random.randrange(1 << 32)
    d = rb(16 * random.choice([1, 2, 7, 8, 9, 32, 256]))
    c = Cipher(algorithms.AES(k), modes.XTS(struct.pack("<QQ", u, 0)))
    e = c.encryptor().update(d)
    for hw in (0, 1):
        check(f"xts enc hw={hw}", ask("xts", hw, "e", k, u, d), e)
        check(f"xts dec hw={hw}", ask("xts", hw, "d", k, u, e), d)
for m, t, o in [(32, 1, 32), (64, 3, 64), (1024, 2, 32), (32768, 4, 64), (16384, 3, 32), (100, 5, 24), (4097, 2, 80)]:
    pw, salt = rb(random.randrange(1, 40)), rb(16)
    check(
        f"argon2id m={m} t={t}",
        ask("argon2id", pw, salt, m, t, o),
        Argon2id(salt=salt, length=o, iterations=t, lanes=1, memory_cost=m).derive(pw),
    )
print(f"crypto: {n} comparisons, {bad} mismatches")
sys.exit(bad > 0)
