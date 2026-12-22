#!/usr/bin/env python3
"""deqp-cmp.py BASE.tsv NEW.tsv: tests whose result differs between two deqp-batch.py runs."""
import sys
from collections import Counter


def load(p):
    return dict(l.rstrip("\n").split("\t") for l in open(p) if "\t" in l)


a, b = load(sys.argv[1]), load(sys.argv[2])
print("base:", dict(Counter(a.values())))
print("new: ", dict(Counter(b.values())))
changed = sorted(n for n in set(a) | set(b) if a.get(n) != b.get(n))
moves = Counter((a.get(n, "Missing"), b.get(n, "Missing")) for n in changed)
for (x, y), c in sorted(moves.items()):
    print(f"{c:6d}  {x} -> {y}")
for n in changed:
    print(f"{a.get(n, 'Missing'):14s} -> {b.get(n, 'Missing'):14s} {n}")
sys.exit(1 if changed else 0)
