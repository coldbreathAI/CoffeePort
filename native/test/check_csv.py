"""Linux host test. Pass a local code_013.c to also exercise the real CSV reader."""

import re
import subprocess
import sys
import tempfile
from pathlib import Path

NATIVE = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(NATIVE.parent))
from core.csv_mario import patch_unit


def reader(source, name):
    body = re.search(
        r"^void f_021CC418\(Cpu[^\n]*\n.*?^\}", source, re.MULTILINE | re.DOTALL
    )
    assert body
    return body[0].replace("void f_021CC418(", f"static void {name}(", 1)


def check(src):
    original = src.read_text(encoding="utf-8")
    new = patch_unit(original)
    assert new.count("nexo_csv_skip(c, ") == 79
    assert patch_unit(new) == new
    assert patch_unit(original.replace("\n", "\r\n")) == new.replace("\n", "\r\n")
    for different in (
        original + " ",
        original.replace("\n", "\r\n", 1),
        original[:-50],
    ):
        assert patch_unit(different) == different
    assert (
        re.sub(
            r'^    nexo_csv_skip\(c, \d+, \d+, \d+\);\n|^#include "nexo_csv.h"\n',
            "",
            new,
            flags=re.MULTILINE,
        )
        == original
    )
    return reader(original, "original") + "\n" + reader(new, "accelerated") + "\n"


def main():
    with tempfile.TemporaryDirectory() as name:
        tmp = Path(name)
        args = ["cc", "-std=gnu11", "-O2", "-fwrapv"]
        if len(sys.argv) > 1:
            (tmp / "csv_pair.h").write_text(check(Path(sys.argv[1])), encoding="utf-8")
            args += ["-DNEXO_TEST_PAIR"]
        for inc in (tmp, NATIVE / "include", NATIVE / "src"):
            args += ["-I", str(inc)]
        args += [str(NATIVE / "test" / "csv_scan.c"), "-o", str(tmp / "check")]
        subprocess.run(args, check=True)
        subprocess.run([tmp / "check"], timeout=15, check=True, cwd=tmp)


if __name__ == "__main__":
    main()
