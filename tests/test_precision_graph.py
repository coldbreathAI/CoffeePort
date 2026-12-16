"""Reference checks for generic PowerPC code discovery and FPR precision."""

import os
import random
import subprocess
import sys
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch


class PrecisionGraph(unittest.TestCase):
    def test_graph_equivalence(self):
        # The translator has process-global module names and options.
        subprocess.run(
            [sys.executable, "-B", str(Path(__file__).resolve())],
            cwd=Path(__file__).resolve().parents[1],
            check=True,
            timeout=90,
        )


def reference_boundaries(recomp, rc):
    rounds = 0
    while True:
        rc._bounds()
        new = set()
        for i, word in enumerate(rc.p.words):
            pc = rc.p.text_lo + 4 * i
            target = recomp.branch_target(pc, word)
            if target is None or not rc.p.in_text(target) or target in rc.entries:
                continue
            if rc.func_of(target) != rc.func_of(pc):
                new.add(target)
        rounds += 1
        if not new:
            return rc.sorted_entries, rounds
        rc.entries.update(new)


def compiler(recomp, words, entries, sites=(), jumps=None):
    lo = 4096
    hi = lo + 4 * len(words)
    rc = object.__new__(recomp.Recompiler)
    rc.p = SimpleNamespace(
        words=words,
        text_lo=lo,
        text_hi=hi,
        in_text=lambda x: lo <= x < hi,
        word=lambda pc: words[(pc - lo) // 4],
        jump_tables=jumps or {},
        entry=lo,
        addr_taken=set(),
        import_calls=set(),
        undef_calls=set(),
    )
    rc.saved_clobbers = set()
    rc.hooks = set()
    rc.sites = set(sites)
    rc.entries = set(entries)
    rc._bounds()
    return rc


def compare(singleflow, rc):
    with patch.object(singleflow.Func, "_compact", lambda self: None):
        old = singleflow.Solver(rc).solve()
    new = singleflow.Solver(rc).solve()
    assert new.entry == old.entry and new.ret == old.ret
    for start in rc.sorted_entries:
        assert old.states(start) == new.states(start), hex(start)
    return sum(len(f.words) for f in new.funcs.values())


def exercise():
    os.environ["WWHD_RECOMP_PLAIN"] = "1"
    vendor = Path("vendor").resolve()
    sys.path[:0] = [str(vendor / "recomp"), str(vendor)]
    import ppc2c
    import recomp
    import singleflow

    rng = random.Random(1837)
    lo = 4096
    nop = 0x60000000
    # A branch into the preceding function exposes another cross-function
    # branch on each pass, even when the first target precedes the first entry.
    words = [nop] * 24
    for i, j in [(20, 12), (13, 8), (9, 4), (5, 2)]:
        words[i] = (18 << 26) | ((j - i) * 4 & 0x03FFFFFC)
    for initial in [{lo, lo + 64}, {lo + 64}, {lo + 1, lo + 64}, set()]:
        expected = reference_boundaries(recomp, compiler(recomp, words, initial))
        rc = compiler(recomp, words, initial)
        rc._fixpoint()
        assert (rc.sorted_entries, rc.fixpoint_rounds) == expected
        if lo + 64 in initial:
            assert rc.fixpoint_rounds == 5

    # A jump into the middle of an integer run must not modify the unreachable
    # prefix. A hook site must still reset the incoming FP information.
    words = [nop] * 104
    words[0] = 48 << 26
    words[4] = 0x4E800420
    words[29] = 0x48000001 | ((64 - 29) * 4)
    words[36] = 0x4E800020
    words[63] = 0x4E800020
    words[-1] = 0x4E800020
    with patch.object(singleflow, "runtime_addresses", set):
        rc = compiler(
            recomp, words, {lo, lo + 256}, {lo + 120}, {lo + 16: (lo + 40, 4)}
        )
        assert compare(singleflow, rc) < len(words) // 2

        # Cover opcodes, XO variations, reverse edges, linked branches, merges,
        # explicit sites, fallthrough, and absolute targets before and after text.
        for _ in range(500):
            n = rng.randrange(12, 180)
            words = [nop] * n
            for i in range(n):
                if rng.randrange(4) == 0:
                    words[i] = rng.getrandbits(32)
                if rng.randrange(12) == 0:
                    j = rng.randrange(-8, n + 8)
                    op = rng.choice((16, 18))
                    flags = rng.randrange(4)
                    displacement = (lo + j * 4) if flags & 2 else (j - i) * 4
                    mask = 0xFFFC if op == 16 else 0x03FFFFFC
                    words[i] = (op << 26) | (displacement & mask) | flags
            initial = {lo + 4 * rng.randrange(n) for _ in range(5)}
            expected = reference_boundaries(recomp, compiler(recomp, words, initial))
            rc = compiler(recomp, words, initial, {lo + 4 * rng.randrange(n)})
            rc._fixpoint()
            assert (rc.sorted_entries, rc.fixpoint_rounds) == expected
            rc.entries.add(lo)
            rc._bounds()
            compare(singleflow, rc)
    for op in range(64):
        if op in (16, 18, 19):
            continue
        for xo in range(1024):
            w = (op << 26) | (xo << 1) | (rng.getrandbits(15) << 11)
            if not singleflow._fp_written(w):
                state = rng.getrandbits(64)
                assert ppc2c.fp_transfer(state, w, True) == state


if __name__ == "__main__":
    exercise()
