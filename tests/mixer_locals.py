"""Cache registers within selected mixer jobs in the private EN/ES build."""
from collections import Counter
from hashlib import sha256
import re

from movie_simd import register_locals

# Fingerprints of the original translation. Audio memory operations, sample
# count, rounding modes and instruction order are left to the same translator.
WORKERS = {
    "82844E68": "fae52b3f09c3926cfbd6b26bdfcb06480c4b813f02db1b4cc90e6cf3345428ec",
    "8284A718": "953b3dd5558ee9b63ed2152a6f257ab7eab53850c3e308e23374aeba3b8caadc",
    "8284D6B0": "eeb1c653fb9cd62eb9fb7ca54b4e2b63532a918ee152bc657cd12789c9753fb4",
    "8284D7D0": "1d444ada68743f1d854ff192bf63712b849fb24c964f02005a9c8d2a2c7c5619",
    "8284F588": "4f076e3ed8c34565709b038b07e5678154bd0b2d2ddddcab0c8deaec63822709",
    "828564A0": "c334c3fdc661f59ca563a2b861e0f4310f1672674af463891bb6b2af729cfd11",
    "82857030": "bbce518546550b5aba076177dcd37f0d216e350c42a24c200224f33061468bfe",
    "82857D40": "efd659fa5bbd2d59c1f7a6634a0e64778626d40dd7004e3d0fbee8dfc788a03c",
}


def lower(address, body):
    if sha256(body.encode()).hexdigest() != WORKERS[address]:
        raise ValueError(f"Unexpected mixer translation for {address}")
    # No guest addresses are assumed disjoint. Only the host context is
    # separate. Keep lr and fpscr in the context even across direct calls.
    return register_locals(body, r"\bctx\.([rfv]\d+)\b")


def prepare(gen, files, folder, tuned):
    marker = re.compile(rb"DEFINE_REX_FUNC\(sub_(" + "|".join(WORKERS).encode() + rb")\)")
    seen = Counter()
    for name in files:
        data = tuned.get(name, gen / name).read_bytes()
        matches = list(marker.finditer(data))
        if not matches:
            continue
        # Use the closing brace rather than the next entry so a movie
        # specialization in this same unit cannot move a fingerprint.
        for match in reversed(matches):
            address = match[1].decode()
            seen[address] += 1
            start = match.end()
            end = data.index(b"\n}", start)
            body = data[start:end].decode().replace("\r\n", "\n").rstrip("\r")
            data = (data[:match.start()] + b'#pragma GCC push_options\n#pragma GCC optimize ("O2")\n'
                    + match[0] + lower(address, body).encode()
                    + b"\n}\n#pragma GCC pop_options\n" + data[end+2:])
        tuned[name] = folder / ("mixer-" + name)
        tuned[name].write_bytes(data)
    if seen != Counter(WORKERS.keys()):
        raise ValueError(f"Expected one definition of each mixer worker, found {seen}")
    print(f"Prepared {len(seen)} mixer workers.", flush=True)
