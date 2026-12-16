"""Optional bounded-scan optimization. All addresses and counts come from a verified profile."""

import hashlib
import re
from collections import Counter

# Leave the last iteration intact: the original PowerPC code sets the pointer,
# length, loaded byte and condition register, including the overflow branch.
_SCAN = re.compile(
    r"^L_(?P<pc>[0-9A-F]{8}): ;\n"
    r"    c->r\[(?P<n>\d+)\] = c->r\[(?P=n)\] \+ 0x00000001u; /\* [^\n]+\*/\n"
    r"    cr_set_s\(c, 0, \(int32_t\)c->r\[(?P=n)\], \(int32_t\)c->r\[(?P<limit>\d+)\]\); /\* [^\n]+\*/\n"
    r"    c->r\[(?P<p>\d+)\] = c->r\[(?P=p)\] \+ 0x00000001u; /\* [^\n]+\*/\n"
    r"    if \(c->cr\[1\]\) \{ goto L_[0-9A-F]{8}; \} /\* [^\n]+\*/\n"
    r"    c->r\[(?P<byte>\d+)\] = ld8\(c->r\[(?P=p)\] \+ 0x00000000u\); /\* [^\n]+\*/\n"
    r"    cr_set_s\(c, 0, \(int32_t\)c->r\[(?P=byte)\], 0\); /\* [^\n]+\*/\n"
    r"    if \(!c->cr\[2\]\) \{ PPC_LOOP\(\); goto L_(?P=pc); \} /\* [^\n]+\*/\n",
    re.MULTILINE,
)


def patch_unit(text: str, expected: str, scans: dict) -> str:
    """Reject an unexpected translation before applying any optimizations."""
    if not scans or not expected:
        return text
    newline = "\r\n" if "\r\n" in text else "\n"
    source = text.replace("\r\n", "\n")
    if source.replace("\n", newline) != text:
        return text
    if hashlib.sha256(source.encode("utf-8")).hexdigest() != expected:
        return text

    counts = Counter()

    def patch_function(fn):
        name = fn[1]
        if name not in scans:
            return fn[0]

        def patch_scan(match):
            n, limit, cursor, byte = map(int, match.groups()[1:])
            if len({n, limit, cursor, byte}) != 4:
                return match[0]
            counts[name] += 1
            label, body = match[0].split("\n", 1)
            return f"{label}\n    nexo_csv_skip(c, {n}, {cursor}, {limit});\n{body}"

        return _SCAN.sub(patch_scan, fn[0])

    patched = re.sub(
        r"^void f_([0-9A-F]{8})\(Cpu[^\n]*\n.*?^\}",
        patch_function,
        source,
        flags=re.MULTILINE | re.DOTALL,
    )
    if counts != scans:
        return text
    patched = patched.replace(
        '#include "funcs.h"\n',
        '#include "funcs.h"\n#include "nexo_csv.h"\n',
        1,
    )
    return patched.replace("\n", newline)
