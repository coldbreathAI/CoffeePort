"""Read the qualified subset of Green Hills C++ names found in Cafe exports.

This is an offline research aid. A symbol does not establish a calling
convention, implicit arguments, a method return type or runtime support.

References for syntax and sample labels:
https://github.com/jackwakefield/ghs-demangler
https://github.com/Chadderz121/ghs-demangle
https://github.com/devkitPro/wut/tree/master/include/nn
"""

import re

_MAX_NAME = 255
_MAX_ARGUMENTS = 32
_MAX_TEXT = 2048
_MAX_DEPTH = 8
_IDENTIFIER = re.compile(r"[A-Za-z_][A-Za-z_0-9]*")
_SCALAR = {
    "b": "bool",
    "c": "char",
    "d": "double",
    "f": "float",
    "i": "int",
    "l": "long",
    "L": "long long",
    "s": "short",
    "v": "void",
    "w": "wchar_t",
}
# Preserve special method tokens verbatim. Compressed names, conversion
# templates and arbitrary reserved prefixes require a different grammar.
_SPECIAL = frozenset(
    [
        "__ct",
        "__dt",
        "__eq",
        "__ne",
        "__as",
        "__opPCc",
        "__mi",
        "__nw",
        "__ami",
        "__apl",
        "__dl",
        "__ge",
        "__gt",
        "__le",
        "__lt",
        "__nwa",
        "__pl",
        "__amu",
        "__dla",
        "__dv",
        "__ml",
    ]
)


class _Reader:
    def __init__(self, value):
        self.text = value
        self.pos = 0

    def peek(self):
        return self.text[self.pos : self.pos + 1]

    def take(self, expected):
        if self.text.startswith(expected, self.pos):
            self.pos += len(expected)
            return True
        return False

    def require(self, expected):
        if not self.take(expected):
            raise ValueError

    def digit(self):
        ch = self.peek()
        if not ch or not "1" <= ch <= "9":
            raise ValueError
        self.pos += 1
        return int(ch)

    def number(self, limit):
        number = self.digit()
        while self.peek().isdigit():
            number = number * 10 + int(self.peek())
            self.pos += 1
        if number > limit:
            raise ValueError
        return number

    def component(self):
        length = self.number(_MAX_NAME)
        name = self.text[self.pos : self.pos + length]
        if len(name) != length or not _IDENTIFIER.fullmatch(name) or "__" in name:
            raise ValueError
        self.pos += length
        return name

    def qualified(self):
        self.require("Q")
        count = self.number(_MAX_DEPTH)
        self.require("_")
        return "::".join(self.component() for _ in range(count))

    def scalar_or_name(self):
        if self.peek() == "Q":
            return self.qualified()
        if self.peek().isdigit():
            return self.component()
        sign = ""
        if self.take("U"):
            sign = "unsigned "
        elif self.take("S"):
            sign = "signed "
        token = self.peek()
        if token not in _SCALAR or (sign and token not in "cislL"):
            raise ValueError
        self.pos += 1
        return sign + _SCALAR[token]

    def parameter(self, depth, *, result=False):
        if depth >= _MAX_DEPTH:
            raise ValueError
        # The pointer/reference belongs outside the array or function.
        if self.take("PF"):
            arguments = self.arguments(depth + 1, nested=True)
            self.require("_")
            returns = self.parameter(depth + 1, result=True)
            if result or "(" in returns:
                raise ValueError
            return f"{returns} (*)({', '.join(arguments)})"
        if self.take("PA") or self.take("RA"):
            indirect = "*" if self.text[self.pos - 2] == "P" else "&"
            count = self.number(1 << 20)
            self.require("_")
            element = self.parameter(depth + 1)
            if result or "(" in element or "&" in element:
                raise ValueError
            return f"{element} ({indirect})[{count}]"

        reference = self.take("R")
        pointers = 0
        while self.take("P"):
            pointers += 1
            if pointers > _MAX_DEPTH:
                raise ValueError
        const = self.take("C")
        base = self.scalar_or_name()
        if base == "void" and not pointers and (reference or const or not result):
            raise ValueError
        return (
            ("const " if const else "")
            + base
            + "*" * pointers
            + ("&" if reference else "")
        )

    def arguments(self, depth=0, *, nested=False):
        if self.take("v"):
            return []
        args = []
        size = 0
        while self.peek() and self.peek() != "_":
            count = 1
            if self.take("e"):
                args.append("...")
                break
            if self.peek() in ("T", "N"):
                if self.take("N"):
                    count = self.digit()
                    if count < 2:
                        raise ValueError
                else:
                    self.require("T")
                # One-based single digits refer to parameters already
                # expanded in this very list, including repeat entries.
                index = self.digit()
                if index > len(args):
                    raise ValueError
                item = args[index - 1]
            else:
                item = self.parameter(depth)
            size += count * (len(item) + 2)
            if len(args) + count > _MAX_ARGUMENTS or size > _MAX_TEXT:
                raise ValueError
            args.extend([item] * count)
        if not args or len(args) > _MAX_ARGUMENTS or (not nested and self.peek()):
            raise ValueError
        return args


def decode(symbol: str) -> dict | None:
    """Return decoded source-level tokens only if the entire name parses."""
    if not isinstance(symbol, str) or len(symbol) > _MAX_NAME or not symbol.isascii():
        return None
    method, marker, tail = symbol.partition("__Q")
    if not marker or not _IDENTIFIER.fullmatch(method):
        return None
    if "__" in method and method not in _SPECIAL:
        return None
    reader = _Reader("Q" + tail)
    try:
        owner = reader.qualified()
        static = reader.take("S")
        const = not static and reader.take("C")
        reader.require("F")
        parameters = reader.arguments()
    except ValueError:
        return None
    if reader.peek() or (method in ("__ct", "__dt") and (const or static)):
        return None
    if method == "__dt" and parameters:
        return None
    return {
        "owner": owner,
        "method": method,
        "parameters": parameters,
        "const": const,
        "static": static,
    }
