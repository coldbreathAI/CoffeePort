"""Independent differential check of integer-only leaf functions, run locally under WSL."""

import collections
import hashlib
import json
import random
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "vendor"))
from rpx import Rpx

MASK = 0xFFFFFFFF


def interpret(words, initial):
    regs = initial[:]
    for w in words:
        op = w >> 26
        t, a, b = (w >> 21) & 31, (w >> 16) & 31, (w >> 11) & 31
        imm = w & 0xFFFF
        if op in (14, 15):  # addi/addis
            n = imm - 65536 if imm >= 32768 else imm
            regs[t] = ((regs[a] if a else 0) + (n << (16 if op == 15 else 0))) & MASK
        elif op in (24, 25, 26, 27):
            value = imm << (16 if op & 1 else 0)
            regs[a] = (regs[t] ^ value) if op >= 26 else (regs[t] | value)
        elif op == 21 and not w & 1:  # rlwinm
            begin, end = (w >> 6) & 31, (w >> 1) & 31
            mask = 0
            for i in range(32):
                if (i - begin) % 32 <= (end - begin) % 32:
                    mask |= 1 << (31 - i)
            regs[a] = ((regs[t] << b) | (regs[t] >> (32 - b))) & mask
        elif op == 31 and not w & 1:
            xo = (w >> 1) & 1023
            if xo == 266:
                regs[t] = (regs[a] + regs[b]) & MASK
            elif xo == 40:
                regs[t] = (regs[b] - regs[a]) & MASK
            elif xo == 235:
                regs[t] = (regs[b] * regs[a]) & MASK
            elif xo == 444:
                regs[a] = regs[t] | regs[b]
            elif xo == 28:
                regs[a] = regs[t] & regs[b]
            elif xo == 316:
                regs[a] = regs[t] ^ regs[b]
            else:
                return None
        else:
            return None
    return regs


def candidates(root, rpx):
    text = rpx.by_name[".text"]
    entries = [
        int(x, 16)
        for x in re.findall(r"void f_([0-9A-F]{8})\(", (root / "funcs.h").read_text())
    ]
    reloc = {addr & ~3 for sec, addr, *_ in rpx.relocs if sec.name == ".text"}
    for start, end in zip(entries, entries[1:] + [text.addr + text.size]):
        count = (end - start) // 4
        if not 2 <= count <= 12 or any(addr in reloc for addr in range(start, end, 4)):
            continue
        words = struct.unpack_from(f">{count}I", text.data, start - text.addr)
        if words[-1] != 0x4E800020 or interpret(words[:-1], [0] * 32) is None:
            continue
        yield start, words[:-1]


def main(root, exe, sdk, qemu):
    meta = json.loads((root / "arm64.json").read_text())
    translation = json.loads((root / "translation.json").read_text())
    lib = root / "libgamecode.a"
    if (
        hashlib.sha256(lib.read_bytes()).hexdigest() != meta["sha256"]
        or hashlib.sha256(exe.read_bytes()).hexdigest() != translation["sha256"]
    ):
        raise RuntimeError("El ejecutable o la biblioteca han cambiado.")
    funcs = list(candidates(root, Rpx(exe)))
    rng = random.Random(9217)
    rng.shuffle(funcs)
    funcs = funcs[:1024]
    if not funcs:
        raise ValueError("Sin funciones aptas para esta comprobación.")
    vectors = [[k] * 32 for k in (0, 0x7FFFFFFF, 0x80000000, MASK)]
    vectors.extend([rng.getrandbits(32) for i in range(32)] for j in range(4))

    def row(values):
        return "{" + ",".join(str(n) + "u" for n in values) + "},\n"

    with tempfile.TemporaryDirectory(prefix="nexo-validate-") as tmp:
        tmp = Path(tmp)
        for f in ("funcs.h", "ppc.h", "inline_leaves.h"):
            shutil.copyfile(root / f, tmp / f)
        with (tmp / "validation.c").open("w") as stream:
            stream.write('#include "funcs.h"\n')
            stream.write(
                "static const unsigned input[][32]={\n"
                + "".join(map(row, vectors))
                + "};\n"
            )
            stream.write("static PpcFunc const functions[]={\n")
            for addr, _ in funcs:
                stream.write(f"f_{addr:08X},\n")
            stream.write("};\nstatic const unsigned expected[][32]={\n")
            for _, words in funcs:
                for v in vectors:
                    stream.write(row(interpret(words, v)))
            stream.write("};\n")
            stream.write("""
static Cpu state;
static __attribute__((noreturn)) void finish(int code) {
    register long status __asm__("x0")=code;
    register long syscall_number __asm__("x8")=93;
    __asm__ volatile ("svc #0" : : "r"(status), "r"(syscall_number) : "memory");
    __builtin_unreachable();
}
void ppc_preempt(Cpu* c) { finish(2); }
void ppc_preempt_again(Cpu* c, PpcFunc f) { finish(3); }
void _start(void) {
    unsigned n=0;
    for (unsigned i=0;i<sizeof(functions)/sizeof(functions[0]);++i) {
        for (unsigned j=0;j<sizeof(input)/sizeof(input[0]);++j,++n) {
            for(unsigned k=0;k<32;++k) state.r[k]=input[j][k];
            functions[i](&state);
            for(unsigned k=0;k<32;++k) if (state.r[k]!=expected[n][k]) finish(4);
        }
    }
    finish(0);
}
""")
        gcc = sdk / "devkitA64/bin/aarch64-none-elf-gcc"
        subprocess.run(
            [
                gcc,
                "-ffreestanding",
                "-D__SWITCH__",
                "-D__SWITCH2__",
                "-O1",
                "-nostdlib",
                "-static",
                "-Wl,--gc-sections,-e,_start",
                "-o",
                "validation",
                "validation.c",
                lib.resolve(),
            ],
            cwd=tmp,
            check=True,
        )
        subprocess.run([qemu, "./validation"], cwd=tmp, check=True, timeout=30)
    summary = {
        "backend": "QEMU AArch64",
        "functions": len(funcs),
        "vectors": len(vectors),
        "cases": len(funcs) * len(vectors),
        "compared_registers": 32,
        "sha256": meta["sha256"],
        "operations": dict(
            collections.Counter(w >> 26 for _, words in funcs for w in words)
        ),
    }
    (root / "validation.json").write_text(json.dumps(summary, indent=2))
    print(summary)


if __name__ == "__main__":
    main(*(Path(s).resolve() for s in sys.argv[1:]))
