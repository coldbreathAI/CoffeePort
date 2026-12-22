"""Exercise the same compatibility plan for unrelated synthetic applications."""

import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from core import automatic, census, compatibility, ports
from tests.test_community_services import ROOT, WW
from tools import generate_accessories


class Compatibility(unittest.TestCase):
    def test_device_contracts(self):
        source = generate_accessories.render()
        self.assertEqual(source, generate_accessories.OUTPUT.read_text("utf-8"))
        host = next(
            (WW.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"), None
        )
        compiler = host or shutil.which("clang++") or shutil.which("g++")
        self.assertTrue(compiler)
        cases = []
        for module, name, _, result in generate_accessories.declarations():
            expected = "0" if result == "BOOL" else "0xffffffffu"
            cases.append(f"check(imp_{module}_{name}, {expected});")
        driver = (
            """
#include <cassert>
#include <cstdint>
struct Cpu { uint32_t args[10]; };
uint32_t arg(Cpu *c, unsigned i) { return c->args[i]; }
void ret(Cpu *c, uint32_t v) { c->args[0] = v; }
bool connected(uint32_t channel) { return channel == 0; }
#define HLE(module, name) void imp_##module##_##name(Cpu *c)
#include "accessories.inc"
void check(void (*fn)(Cpu*), uint32_t expected) {
    Cpu cpu{};
    for (auto& a : cpu.args) a = 0xffffffffu;
    fn(&cpu);
    assert(cpu.args[0] == expected);
    for (unsigned i = 1; i < 10; ++i) assert(cpu.args[i] == 0xffffffffu);
}
int main() {
    Cpu cpu{};
    imp_padscore_WPADGetBLCalibration(&cpu);
    assert(cpu.args[0] == uint32_t(-4));
"""
            + "\n".join(cases)
            + "\n}\n"
        )
        with tempfile.TemporaryDirectory() as work:
            exe = Path(work) / "devices.exe"
            cpp = Path(work) / "check.cpp"
            cpp.write_text(driver, encoding="ascii")
            subprocess.run(
                [
                    compiler,
                    "-std=c++20",
                    "-static",
                    "-I",
                    ROOT / "native/src/hle",
                    cpp,
                    "-o",
                    exe,
                ],
                cwd=work,
                check=True,
                timeout=60,
            )
            subprocess.run([exe], cwd=work, check=True, timeout=10)

    def test_catalog_binding(self):
        spec = next(s for _, s in ports.engines() if s.get("type") == "automatic")
        exports = set(spec["exports"])
        providers = spec["service_providers"]
        self.assertLessEqual(providers.keys(), exports)
        # Reconstruct each pair using the longest registered library prefix.
        libs = sorted(compatibility._SYSTEM, key=len, reverse=True)
        imports = {}
        for symbol in exports:
            library = next(m for m in libs if symbol.startswith("imp_" + m + "_"))
            name = symbol[len(library) + 5 :]
            imports.setdefault(library.upper() + ".RPL", []).append(name)
        module = {
            "name": "sample.rpx",
            "sha256": "a" * 64,
            "imports": imports,
            "architecture": "PowerPC 32-bit big-endian",
        }
        binding = compatibility.plan(spec, module)
        self.assertEqual(binding.resolved, exports)
        self.assertEqual(binding.providers, providers)
        self.assertEqual(binding.blocked, [])
        self.assertEqual(len(binding.aliases), len(exports))
        for title in ("0005000011111111", "0005000022222222"):
            data = {
                "kind": "base",
                "title_id": title,
                "version": 1,
                "modules": [module],
            }
            selected = automatic.bind(spec, data, module)
            self.assertEqual(selected["adapted_services"], providers)
            self.assertEqual(len(automatic.alias_flags(selected)), len(exports))
        # Never turn a policy label into a missing implementation.
        old = dict(spec, exports=exports - {"imp_sndcore2_AXInit"})
        self.assertEqual(automatic.missing(old, module), ["imp_SNDCORE2.RPL_AXInit"])
        self.assertIsNone(automatic.bind(old, data, module))
        data["modules"].append({"name": "sndcore2.rpl"})
        self.assertIsNone(automatic.bind(spec, data, module))
        for library, name in [
            ("sNdCoRe2", "axinit"),
            ("snd", "core_AXInit"),
            ("nn", "ac_ACConnect"),
            ("camera", "CAMInit;bad"),
            ("other", "AXInit"),
        ]:
            with self.subTest(library=library, name=name):
                self.assertTrue(automatic.missing(spec, {"imports": {library: [name]}}))
        data_import = {"camera": ["CAMInit"]}
        self.assertEqual(
            automatic.missing(
                spec, {"imports": data_import, "data_imports": data_import}
            ),
            ["data_camera_CAMInit"],
        )

    def test_service_report(self):
        spec = next(s for _, s in ports.engines() if s.get("type") == "automatic")
        imports = {
            "SNDCORE2.RPL": ["AXInit"],
            "nn_ac": ["ACConnect"],
            "camera": ["CAMInit"],
            "tve": ["TVEIsCECEnable"],
            "nn_save": ["SAVEOpenDirOtherApplication"],
            "nn_acp": ["ACPAssignTitlePatch"],
        }
        module = {"name": "test.rpx", "sha256": "f" * 64, "imports": imports}
        data = {
            "title": "Sample",
            "title_id": "0005000011111111",
            "version": 1,
            "modules": [module],
        }
        result = census.inspect_title(data, spec)
        self.assertEqual(len(result["symbols"]), len(imports))
        for row in result["symbols"]:
            self.assertFalse(row["blocking"])
            self.assertEqual(row["support"], "partial")
            self.assertTrue(row["policy_test"])
