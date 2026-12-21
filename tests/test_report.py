import json
import tempfile
import unittest
from html.parser import HTMLParser
from pathlib import Path
from urllib.parse import unquote

from core import library
from core.report import render

if __package__:
    from .spanish import ES
else:
    from spanish import ES


class Inspector(HTMLParser):
    def __init__(self, html):
        super().__init__()
        self.tags = []
        self.urls = []
        self.completed = []
        self.in_step = False
        self.feed(html)
        self.close()

    def handle_starttag(self, tag, attrs):
        self.tags.append(tag)
        self.urls.extend(value for key, value in attrs if key in ("href", "src"))
        if tag == "li" and dict(attrs).get("class") == "done":
            self.in_step = True

    def handle_data(self, data):
        if self.in_step:
            self.completed.append(data)

    def handle_endtag(self, tag):
        if tag == "li":
            self.in_step = False


class ReportTest(unittest.TestCase):
    def test_minimal(self):
        html = render(
            {
                "title": "",
                "title_id": "0005000012345678",
                "version": None,
                "kind": "dlc",
                "modules": [],
                "translation": None,
            }
        )
        dom = Inspector(html)
        self.assertIn(ES["additional_content"], html)
        self.assertIn("<h1>0005000012345678</h1>", html)
        self.assertIn(ES["playable_port_pending"], html)
        self.assertIn(ES["no_modules_analyzed"], html)
        self.assertNotIn("None", html)
        self.assertEqual(dom.completed, [ES["prepared"]])
        self.assertEqual(dom.urls, ["manifest.json"])
        self.assertNotIn("script", dom.tags)

    def test_translation_stages(self):
        tr = {"functions": 12345, "files": 4, "unhandled": 0}
        data = {"translation": tr, "title": "Sample", "version": 0, "bytes": 1024**3}
        html = render(data)
        self.assertIn(ES["version_zero"], html)
        self.assertIn("1,00 GiB", html)
        self.assertIn("12 345", html)
        self.assertIn(ES["no_untranslated_instructions_html"], html)
        self.assertEqual(Inspector(html).completed, [ES["prepared"], ES["generated_c"]])
        tr["arm64"] = True
        html = render(data)
        self.assertEqual(Inspector(html).completed, [ES["prepared"], ES["generated_c"], ES["arm64_library"]])
        self.assertIn(ES["playable_port_pending"], html)

    def test_pending_per_module_and_library(self):
        hle = {
            "function_count": 4,
            "matched_count": 1,
            "unmatched_count": 3,
            "unmatched": {"foo": ["A1"], "bar": ["B1", "B2"]},
            "data_imports": {"baz": ["C1"]},
        }
        html = render(
            {
                "modules": [
                    {"name": "main.rpx", "hle": hle, "imports": {"foo": ["A1", "matchedSymbol"]}},
                    {"name": "util.rpl", "imports": {"qux": ["D1"]}},
                ]
            }
        )
        self.assertEqual(Inspector(html).tags.count("details"), 4)
        self.assertIn(ES["three_unmatched"], html)
        self.assertLess(html.index("<summary>bar"), html.index("<summary>foo"))
        self.assertIn(ES["imported_data_uncompared"], html)
        self.assertIn(ES["imports_uncompared"], html)
        self.assertIn("D1", html)
        self.assertNotIn("matchedSymbol", html)

    def test_untrusted_names_are_text(self):
        text = """</title><script>1</script><img src="outside"><a href='outside'>&"""
        html = render(
            {
                "title": text,
                "product_code": text,
                "format": text,
                "warnings": [text],
                "modules": [
                    {
                        "name": text,
                        "sha256": text,
                        "architecture": text,
                        "hle": {"unmatched": {text: [text]}},
                    }
                ],
            }
        )
        dom = Inspector(html)
        self.assertEqual(dom.urls, ["manifest.json"])
        self.assertNotIn("script", dom.tags)
        self.assertNotIn("img", dom.tags)
        self.assertNotIn(text, html)
        self.assertIn("&lt;script&gt;1&lt;/script&gt;", html)
        self.assertIn("default-src 'none'", html)


class PortReportTest(unittest.TestCase):
    def setUp(self):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.output = Path(work.name)
        self.tid = "0005000012345678"
        self.project = self.output / "Proyectos" / f"{self.tid}-v0-0123456789ab-port02"
        folder = self.project / "Switch2"
        folder.mkdir(parents=True)
        self.full = folder / "Full game #1.zip"
        self.update = folder / "Update-Ω.zip"
        self.full.touch()
        self.update.touch()
        self.port = {
            "status": "ready",
            "message": ES["packages_verified"],
            "profile": "Mario",
            "version": "v0.1.1",
            "zip": str(self.full),
            "update_zip": str(self.update),
        }
        self.data = {
            "title": "Game",
            "title_id": self.tid,
            "version": 0,
            "kind": "base",
            "bytes": 123,
            "translation": {"files": 2, "arm64": True},
            "port": self.port,
        }

    def publish(self, project, data):
        (project / "manifest.json").write_text(json.dumps(data), encoding="utf-8")
        (project / "Informe.html").write_text(render(data, project), encoding="utf-8")

    def index(self):
        library.update(self.output)
        index = json.loads((self.output / "Biblioteca.json").read_text(encoding="utf-8"))
        html = (self.output / "Biblioteca.html").read_text(encoding="utf-8")
        for url in Inspector(html).urls:
            self.assertTrue((self.output / unquote(url)).is_file(), url)
        return index[self.tid][0], html

    def test_ready_includes_relative_links_after_move(self):
        old = Path("C:/original") / self.project.name / "Switch2"
        self.port.update(zip=str(old / self.full.name), update_zip=str(old / self.update.name))
        html = render(self.data, self.project)
        dom = Inspector(html)
        self.assertEqual(dom.completed, [ES["prepared"], ES["generated_c"], ES["arm64_library"], ES["port_ready"]])
        self.assertNotIn(ES["playable_port_pending"], html)
        self.assertIn(ES["mario_edition"], html)
        self.assertIn(ES["port_ready_version"], html)
        self.assertNotIn("original", html)
        self.assertEqual(
            dom.urls,
            ["manifest.json", "Switch2/Full%20game%20%231.zip", "Switch2/Update-%CE%A9.zip"],
        )

    def test_custom_author_and_version_escaped_in_reports(self):
        from core.presentation import make_report

        self.port.update(author="Zoë <script> & Co", version="1.0.2")
        self.data.update(files=2)
        self.publish(self.project, self.data)
        item, index = self.index()
        self.assertEqual(item["port"]["author"], self.port["author"])
        self.assertEqual(item["port"]["version"], self.port["version"])
        path = self.project / "Informe.html"
        for html in (
            index, path.read_text("utf-8"),
            make_report(path, "en").read_text("utf-8"),
            make_report(path, "es").read_text("utf-8"),
        ):
            self.assertIn("Zoë &lt;script&gt; &amp; Co", html)
            self.assertIn(self.port["version"], html)
            self.assertNotIn("script", Inspector(html).tags)

    def test_port_version_preserves_the_complete_custom_label(self):
        for value in ("v1.2", "V1.2", "version-2", "beta"):
            self.port["version"] = value
            self.publish(self.project, self.data)
            item, index = self.index()
            self.assertEqual(item["port"]["version"], value)
            self.assertIn(ES["port_ready_prefix"] + value, index)
            self.assertIn(ES["port_ready_prefix"] + value, render(self.data, self.project))

    def test_pending_and_error_suppress_existing_packages_and_escape_text(self):
        message = '<script>x</script><img src="outside">'
        (self.project / "Diagnostico-port.json").write_text("{}", encoding="utf-8")
        self.port.update(
            profile=message, message=message, version=message, diagnostic="Diagnostico-port.json"
        )
        self.data["warnings"] = [message, ES["warning_and_review"]]
        for state, stage in (("pending", ES["process_pending"]), ("error", ES["port_creation_error"])):
            with self.subTest(state=state):
                self.port["status"] = state
                self.publish(self.project, self.data)
                item, index = self.index()
                self.assertEqual(item["stage"], stage)
                self.assertEqual(item["warnings"], [ES["warning_and_review"]])
                for html in (render(self.data, self.project), index):
                    dom = Inspector(html)
                    self.assertIn(stage, html)
                    self.assertNotIn(stage, dom.completed)
                    self.assertIn("&lt;script&gt;x&lt;/script&gt;", html)
                    self.assertIn(ES["warning_and_review_html"], html)
                    self.assertNotIn("script", dom.tags)
                    self.assertNotIn("img", dom.tags)
                    self.assertFalse(any(url.endswith(".zip") for url in dom.urls))
                    self.assertEqual(
                        any(url.endswith("Diagnostico-port.json") for url in dom.urls), state == "pending"
                    )

    def test_unavailable_or_invalid_archives(self):
        for name in (
            "../Switch2/bad.zip",
            "https://example.com/Switch2/bad.zip",
            "Switch2/game.exe",
            "Switch2/missing.zip",
            None,
        ):
            with self.subTest(name=name):
                self.port["zip"] = name
                html = render(self.data, self.project)
                self.assertIn(ES["port_creation_error"], html)
                self.assertNotIn(ES["port_ready"], html)
                self.assertEqual(Inspector(html).urls, ["manifest.json"])

    def test_compiler_failure_links_only_the_current_log(self):
        code = self.project / "Codigo"
        code.mkdir()
        (code / "funcs.h").touch()
        (self.project / "traductor.log").touch()
        self.data["translation"] = {"files": 2}
        self.data["port"] = {"status": "error", "message": ES["see_project_compiler_log"]}
        self.assertEqual(Inspector(render(self.data, self.project)).urls, ["manifest.json"])
        trace = self.project / "compilador.log"
        trace.touch()
        self.publish(self.project, self.data)
        item, index = self.index()
        dom = Inspector(render(self.data, self.project))
        self.assertEqual(dom.completed, [ES["prepared"], ES["generated_c"]])
        self.assertEqual(dom.urls, ["manifest.json", "compilador.log"])
        self.assertEqual(item["port"]["trace"], trace.relative_to(self.output).as_posix())
        self.assertIn(ES["last_stage_c"], index)
        self.assertNotIn("traductor.log", index)

    def test_new_edition_preserves_arm64_and_diagnostic_without_installation(self):
        code = self.project / "Codigo"
        code.mkdir()
        (code / "libgamecode.a").touch()
        (self.project / "Diagnostico-port.json").write_text("{}", encoding="utf-8")
        self.data["port"] = {
            "status": "pending",
            "message": ES["missing_edition_profile"],
            "diagnostic": "Diagnostico-port.json",
        }
        self.publish(self.project, self.data)
        item, index = self.index()
        self.assertEqual(item["stage"], ES["unsupported_edition"])
        self.assertIn(ES["last_stage_arm64"], index)
        self.assertNotIn(ES["port_ready"], index)
        self.assertEqual(
            Inspector(render(self.data, self.project)).urls, ["manifest.json", "Diagnostico-port.json"]
        )

    def test_index_separates_arm64_from_port_and_rechecks_packages(self):
        tid = "0005000012345679"
        other = self.project.with_name(f"{tid}-v0-abcdef012345")
        (other / "Codigo").mkdir(parents=True)
        (other / "Codigo/libgamecode.a").touch()
        data = dict(self.data, title_id=tid, title="Other")
        data.pop("port")
        self.publish(other, data)
        self.publish(self.project, self.data)
        item, html = self.index()
        self.assertEqual(item["stage"], ES["port_ready"])
        self.assertIn(ES["arm64_library"], html)
        self.assertEqual(html.count(ES["port_ready"]), 1)
        self.assertNotIn(str(self.output), html)
        self.assertEqual(item["port"]["zip"], self.full.relative_to(self.output).as_posix())
        self.assertEqual(item["port"]["update_zip"], self.update.relative_to(self.output).as_posix())
        self.assertEqual(sum(url.endswith(".zip") for url in Inspector(html).urls), 2)
        self.update.unlink()
        item, html = self.index()
        self.assertEqual(item["stage"], ES["port_ready"])
        self.assertNotIn(ES["packages_verified"], html)
        self.assertEqual(sum(url.endswith(".zip") for url in Inspector(html).urls), 1)
        self.full.unlink()
        item, html = self.index()
        self.assertEqual(item["port"]["status"], "error")
        self.assertNotIn(ES["port_ready"], html)
        self.assertFalse(any(url.endswith(".zip") for url in Inspector(html).urls))


if __name__ == "__main__":
    unittest.main()
