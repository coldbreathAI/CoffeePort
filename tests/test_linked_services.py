"""A runtime lookup can depend on functions absent from the static RPX imports."""

import io
import json
import unittest
import zlib
from unittest.mock import patch

from core import ports, presentation, rpx
from tools import pack


class LinkedServices(unittest.TestCase):
    def setUp(self):
        self.spec = {
            "type": "automatic",
            "exports": ["imp_example_Start", "imp_example_View"],
            "dynamic_exports": ["imp_example_View"],
        }
        self.entries = set(self.spec["exports"])
        self.symbols = (
            "0000000001234560 b _ZL21hle_reg_example_Start\r\n"
            "0000000001234590 b _ZL20hle_reg_example_View\r\n"
        )

    def test_registered_dynamic_function_with_no_static_import(self):
        ports.verify_linked_services(self.spec, self.symbols, self.entries)

    def test_missing_body_is_detected(self):
        with self.assertRaisesRegex(ValueError, "imp_example_View"):
            ports.verify_linked_services(self.spec, self.symbols, {"imp_example_Start"})

    def test_missing_registration_is_detected_even_when_function_exists(self):
        names = self.symbols.replace("hle_reg_example_View", "hle_reg_example_View2")
        with self.assertRaisesRegex(ValueError, "imp_example_View") as failure:
            ports.verify_linked_services(self.spec, names, self.entries)
        self.assertIn("imp_example_View", presentation.readable(failure.exception, "en"))
        self.assertIn("imp_example_View", presentation.readable(failure.exception, "es"))

    def test_missing_dynamic_function_in_manifest_is_detected(self):
        self.spec["exports"] = ["imp_example_Start"]
        with self.assertRaisesRegex(ValueError, "imp_example_View"):
            ports.verify_linked_services(self.spec, self.symbols, self.entries)

    def test_integrated_engine_has_its_own_linkage(self):
        ports.verify_linked_services({"format": 1}, "", set())

    def test_comparison_uses_engine_exports_instead_of_the_reference_list(self):
        example = {
            "imports": {"sample.rpl": ["Unlisted", "Loaded", "Data"]},
            "data_imports": {"sample.rpl": ["Data"]},
        }
        registry = {"type": "automatic", "exports": ["imp_sample_Loaded"]}
        with patch.object(ports, "engines", return_value=[(None, registry)]):
            report = rpx.compare_hle(example)
        self.assertEqual(report["unmatched"], {"sample.rpl": ["Unlisted"]})
        self.assertEqual(report["matched_count"], 1)

    def test_detects_dynamic_library_names_without_promoting_them_to_imports(self):
        names = b"\0module.rpl\0sub_system.rpl\0module.rpl\0old.rpl.txt\0"
        section = rpx._Section(0, 1, 2, 0x10000000, 0, len(names), 0, 0, 4, 0)
        imports = {"coreinit.rpl": ["OSDynLoad_FindExport"]}
        for packed in (False, True):
            payload = len(names).to_bytes(4, "big") + zlib.compress(names) if packed else names
            desc = section._replace(
                flags=section.flags | (rpx._ZLIB if packed else 0), size=len(payload)
            )
            self.assertEqual(
                rpx._named_modules(io.BytesIO(payload), [desc], imports),
                ["module", "sub_system"],
            )
        self.assertEqual(rpx._named_modules(io.BytesIO(names), [section], {}), [])
        self.assertEqual(
            rpx._named_modules(io.BytesIO(names), [section._replace(flags=6)], imports),
            [],
        )
        self.assertEqual(imports, {"coreinit.rpl": ["OSDynLoad_FindExport"]})

    def test_distribution_requires_the_dynamic_module_even_without_static_imports(self):
        declarations = json.loads((pack.ROOT / "vendor/hle.json").read_text("utf-8"))
        required = [f"imp_{lib}_{name}" for lib, name in declarations]
        self.assertGreaterEqual(len(required), 410)
        spec = dict(
            self.spec,
            exports=required,
            dynamic_exports=required,
            files={"hle_erreula.o": "a" * 64, "hle_swkbd.o": "b" * 64},
            link=["@KIT@/hle_erreula.o", "@KIT@/hle_swkbd.o"],
        )
        pack.check_dynamic_services(spec)
        for key in ("link", "files", "exports", "dynamic_exports"):
            with self.subTest(key=key), self.assertRaisesRegex(ValueError, "engine"):
                pack.check_dynamic_services({**spec, key: []})
        for obj in spec["link"]:
            with self.subTest(obj=obj), self.assertRaisesRegex(ValueError, "dynamic service"):
                pack.check_dynamic_services({**spec, "link": [obj]})
