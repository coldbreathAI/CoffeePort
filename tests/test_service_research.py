"""Research leads may never silently become runtime bindings."""

import unittest

from tools.service_research import leads


class ServiceResearch(unittest.TestCase):
    def test_exact_export_and_module(self):
        code = """
// RegisterFunctionExport(Example);
unsigned Header(unsigned request, int* result) { return 1; }
RegisterFunctionExportName("Example__FUiPi", Header);
cafeExportRegisterFunc(Header, "elsewhere", "Foreign", LogType::Test);
"""
        wanted = {("example", s) for s in ("Example", "Example__FUiPi", "Foreign")}
        found = leads("fixture.cpp", "example", code, wanted)
        self.assertNotIn("Example", found)
        self.assertNotEqual(found.get("Foreign", {}).get("kind"), "candidate")
        self.assertEqual(found["Example__FUiPi"]["host_parameters"], 2)
        self.assertEqual(found["Example__FUiPi"]["line"], 3)
        self.assertEqual(leads("fixture.cpp", "other", code, wanted), {})

    def test_ambiguous_or_raw_handler(self):
        code = """
int Foo(int x) { return x; }
int Foo() { return 0; }
void Entry(PPCInterpreter_t* cpu) {}
RegisterFunctionExport(Foo);
cafeExportRegisterFunc(Entry, "example", "Bar", LogType::Test);
"""
        wanted = {("example", "Foo"), ("example", "Bar")}
        found = leads("fixture.cpp", "example", code, wanted)
        self.assertEqual({value["kind"] for value in found.values()}, {"registration"})
        self.assertEqual(set(found), {"Foo", "Bar"})
