"""Offline wut reference tests with public symbols only."""

import unittest

from core import wut_reference as wut


class WutReferenceTests(unittest.TestCase):
    def test_exact_module_and_symbol(self):
        hit = wut.lookup("coreinit.rpl", "OSGetTime")
        self.assertEqual(hit, wut.lookup("coreinit", "OSGetTime"))
        self.assertEqual(hit["kind"], "function")
        self.assertEqual(hit["signature"], "OSTime OSGetTime();")
        self.assertEqual(hit["header"], "include/coreinit/time.h")
        self.assertIn("cafe/coreinit.def", hit["source"])
        self.assertIn(wut.VERSION, hit["source"])
        self.assertFalse(hit["verified"])
        for module, name in [
            ("gx2", "OSGetTime"),
            ("coreinit", "osgettime"),
            ("coreinit", "OSGetTimeEx"),
            ("CoreInit", "OSGetTime"),
            ("coreinit", "memcpy"),  # Commented out in wut.
            ("", "OSGetTime"),
        ]:
            with self.subTest(module=module, name=name):
                self.assertEqual(wut.lookup(module, name), {})

    def test_data_and_missing_declarations(self):
        allocator = wut.lookup("coreinit", "MEMAllocFromDefaultHeap")
        self.assertEqual(allocator["kind"], "data")
        self.assertEqual(
            allocator["signature"],
            "extern MEMAllocFromDefaultHeapFn MEMAllocFromDefaultHeap;",
        )
        self.assertFalse(allocator["verified"])
        wrapped = wut.lookup("coreinit", "exit")
        self.assertEqual(wrapped["kind"], "function")
        self.assertEqual(wrapped["signature"], "")
        self.assertEqual(wrapped["header"], "")
        self.assertFalse(wrapped["verified"])

    def test_all_entries(self):
        entries = wut._index()
        self.assertEqual(len(entries), 6489)
        self.assertEqual(len({module for module, _ in entries}), 62)
        self.assertEqual(sum(kind == "data" for kind, _, _ in entries.values()), 83)
        self.assertEqual(sum(bool(header) for _, header, _ in entries.values()), 1808)
        for (_, name), (kind, header, signature) in entries.items():
            self.assertIn(kind, ("data", "function"))
            self.assertEqual(bool(header), bool(signature))
            if header:
                self.assertTrue(header.startswith("include/"))
                self.assertTrue(signature.endswith(";"))
                self.assertIn(name + ("(" if kind == "function" else ";"), signature)
