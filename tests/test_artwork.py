"""Preview regression tests. No network, user folders, or real game files."""

import io
import json
import struct
import tempfile
import time
import unittest
import zipfile
from email.message import Message
from pathlib import Path
from unittest.mock import patch

from PIL import Image

from core import artwork
from tests.spanish import ES


def picture(fmt="TGA", size=(128, 128), color="orange"):
    data = io.BytesIO()
    Image.new("RGB", size, color).save(data, fmt)
    return data.getvalue()


_META = f"""<menu>
  <product_code>WUP-P-A99P</product_code><title_id>00050000a9b9c9d9</title_id>
  <longname_en>Sample  Test</longname_en><longname_es>{ES["artwork_title"]}</longname_es>
</menu>"""
_URL = "https://www.nintendo.com/eu/media/images/test/"
_DOC = {
    "title": "Test catalog",
    "product_code_txt": ["WUPPA99P"],
    "image_url_sq_s": _URL + "icon.png",
    "image_url_h2x1_s": _URL + "banner_image500w.jpg",
}


class Previews(unittest.TestCase):
    def setUp(self):
        area = tempfile.TemporaryDirectory()
        self.addCleanup(area.cleanup)
        self.root = Path(area.name)
        self.cache = self.root / "cache"
        self.game = self.root / "User input"
        (self.game / "meta").mkdir(parents=True)
        (self.game / "code").mkdir()
        (self.game / "meta/meta.xml").write_text(_META, "utf8")
        self.fetch = patch.object(artwork, "_fetch", side_effect=self.serve)
        self.mock = self.fetch.start()
        self.addCleanup(self.fetch.stop)
        self.doc = dict(_DOC)

    def serve(self, url, *args):
        if url.startswith(artwork._CATALOG):
            return json.dumps({"response": {"docs": [self.doc]}}).encode()
        if url == _URL + "icon.png":
            return picture("PNG", (512, 512))
        if url == _URL + "banner.jpg":
            return picture("JPEG", (1600, 800))
        raise AssertionError(url)

    def detect(self, path=None, **kwargs):
        return artwork.detect(path or self.game, cache=self.cache, **kwargs)

    def local_pair(self):
        (self.game / "meta/iconTex.tga").write_bytes(picture())
        (self.game / "meta/bootTvTex.tga").write_bytes(picture(size=(1280, 720)))

    def test_components_localized_no_network_or_changes(self):
        self.local_pair()
        (self.game / "code/hello.rpx").write_bytes(b"fixture")
        for path in (
            self.game,
            self.game / "meta",
            self.game / "code/hello.rpx",
            self.game / "meta/meta.xml",
        ):
            art = self.detect(path, lang="es")
            self.assertEqual(
                (art.title, art.title_id, art.source),
                (ES["artwork_title"], "00050000A9B9C9D9", "local"),
            )
            self.assertTrue(art.icon.startswith(b"\x89PNG"))
            self.assertTrue(art.background.startswith(b"\xff\xd8"))
        self.assertEqual(self.detect().title, "Sample Test")
        self.assertEqual(len(list(self.cache.rglob("*.png"))), 1)
        self.assertEqual(len(list(self.cache.rglob("*.jpg"))), 1)
        self.assertEqual(sorted(p.name for p in self.game.iterdir()), ["code", "meta"])
        self.mock.assert_not_called()

    def test_gamepad_fallback_when_tv_corrupt(self):
        (self.game / "meta/bootTvTex.tga").write_bytes(b"bad")
        (self.game / "meta/bootDrcTex.tga").write_bytes(picture(size=(854, 480)))
        art = self.detect(online=False)
        self.assertEqual(Image.open(io.BytesIO(art.background)).size, (854, 480))
        self.assertFalse(art.icon)
        self.mock.assert_not_called()

    def test_zip_nested_memory_only_and_no_cross_title_pairing(self):
        z = self.root / "input.zip"
        with zipfile.ZipFile(z, "w", compression=zipfile.ZIP_DEFLATED) as out:
            out.writestr("a/META/meta.XML", _META.encode("utf-16-le") + b"\0")
            out.writestr("a/meta/iconTex.tga", picture())
            out.writestr("a/meta/bootTvTex.tga", picture(size=(320, 180)))
            out.writestr("a/content/unneeded.dat", b"sample")
        self.assertEqual(self.detect(z).title, "Sample Test")
        self.assertTrue(self.detect(z).background)
        self.assertFalse((self.root / "a").exists())
        with zipfile.ZipFile(z, "a") as out:
            out.writestr("b/meta/iconTex.tga", picture())
        self.assertEqual(self.detect(z), artwork.Artwork())
        self.mock.assert_not_called()

    def test_broken_input_placeholder_and_network_disabled(self):
        (self.game / "meta/meta.xml").write_text("<!DOCTYPE a><r/>")
        self.assertEqual(self.detect(), artwork.Artwork())
        for product in ("WUP-P-ABCD", "WUP-P-T/../", "WUP-P-XXXX"):
            (self.game / "meta/meta.xml").write_text(
                _META.replace("WUP-P-A99P", product), "utf8"
            )
            self.assertFalse(self.detect().source)
        self.assertEqual(self.detect(cancelled=lambda: True), artwork.Artwork())
        z = self.root / "input.zip"
        z.write_bytes(b"PK\x03\x04bad")
        self.assertEqual(self.detect(z), artwork.Artwork())
        self.mock.assert_not_called()

    def test_project_points_to_local_data_and_rejects_replaced_title(self):
        stored = self.root / "Datos" / "test" / "Juego" / "meta"
        stored.mkdir(parents=True)
        (stored / "meta.xml").write_text(_META, "utf8")
        (stored / "iconTex.tga").write_bytes(picture())
        project = self.root / "Proyectos/Test"
        project.mkdir(parents=True)
        meta = {
            "title_id": "00050000A9B9C9D9",
            "title": "Saved",
            "data_path": "../../Datos/test/Juego",
        }
        manifest = project / "manifest.json"
        manifest.write_text(json.dumps(meta))
        for path in (
            project,
            manifest,
            project / "Resumen.html",
            project / "Report.html",
        ):
            self.assertEqual(self.detect(path, online=False).source, "local")
        meta["title_id"] = "00050000AABBCCDD"
        manifest.write_text(json.dumps(meta))
        self.assertEqual(
            self.detect(project), artwork.Artwork("Saved", "00050000AABBCCDD")
        )
        self.mock.assert_not_called()

    def test_external_manifest_uses_cache_after_explicit_selection(self):
        self.local_pair()
        project = self.root / "Proyectos/Test"
        project.mkdir(parents=True)
        meta = {
            "title_id": "00050000A9B9C9D9",
            "title": "Saved",
            "data_path": "../../User input",
            "product_code": "WUP-P-A99P",
        }
        (project / "manifest.json").write_text(json.dumps(meta))
        self.assertFalse(self.detect(project, online=False).source)
        selected = self.detect()
        cached = self.detect(project)
        self.assertEqual(
            (cached.source, cached.icon, cached.background),
            ("cache", selected.icon, selected.background),
        )
        self.mock.assert_not_called()

    def test_metadata_only_gets_both_media_and_reuses_offline(self):
        self.assertFalse(self.detect(online=False).source)
        self.mock.assert_not_called()
        a = self.detect(lang="es")
        self.assertEqual(a.title, ES["artwork_title"])
        self.assertEqual(a.source, "online")
        self.assertEqual(self.mock.call_count, 3)
        requests = [args[0][0] for args in self.mock.call_args_list]
        self.assertIn("A99P", requests[0])
        self.assertNotIn("User", requests[0])
        self.assertNotIn(ES["artwork_title_keyword"], requests[0])
        self.assertNotIn("A9B9C9D9", requests[0])
        self.assertEqual(Image.open(io.BytesIO(a.icon)).size, (384, 384))
        self.assertEqual(Image.open(io.BytesIO(a.background)).size, (1280, 640))
        self.mock.reset_mock()
        b = self.detect(lang="es", online=False)
        self.assertEqual(
            (b.source, b.icon, b.background), ("cache", a.icon, a.background)
        )
        self.mock.assert_not_called()
        self.assertEqual(
            sorted(p.name for p in (self.cache / "WUP-P-A99P-es").iterdir()),
            ["background.jpg", "catalog.json", "icon.png"],
        )

    def test_batch_project_reads_its_own_complete_archive_and_caches(self):
        project = self.root / "Proyectos/Test"
        (project / "Switch2").mkdir(parents=True)
        name = "Trial Run + Zoë-Switch2-1.0.0-completo-privado.zip"
        metadata = {
            "title_id": "00050000A9B9C9D9",
            "title": "Saved",
            "data_path": "../../Missing input",
            "product_code": "WUP-P-A99P",
            "port": {"status": "ready", "zip": str(self.root / "elsewhere" / name)},
        }
        (project / "manifest.json").write_text(json.dumps(metadata))
        with zipfile.ZipFile(project / "Switch2" / name, "w") as archive:
            archive.writestr("switch/id/game/meta/meta.xml", _META)
            archive.writestr("switch/id/game/meta/iconTex.tga", picture())
            archive.writestr(
                "switch/id/game/meta/bootTvTex.tga", picture(size=(320, 180))
            )
            archive.writestr("switch/id/game/content/extras/meta/meta.xml", b"ignored")
        self.assertEqual(self.detect(project / "Report.html").source, "local")
        self.assertEqual(self.detect(project).source, "cache")
        self.mock.assert_not_called()

    def test_local_thumbnail_wins_and_download_fills_only_missing_background(self):
        (self.game / "meta/iconTex.tga").write_bytes(picture())
        a = self.detect()
        self.assertTrue(a.icon and a.background)
        self.assertEqual((a.source, self.mock.call_count), ("mixed", 2))
        self.assertEqual(self.mock.call_args_list[1][0][0], _URL + "banner.jpg")

    def test_catalogue_rejects_wrong_game_untrusted_link_and_nonimage(self):
        self.doc["product_code_txt"] = ["WUPPBBBB"]
        self.assertFalse(self.detect().source)
        self.assertFalse(self.detect().source)
        self.assertEqual(self.mock.call_count, 1)
        self.doc.update(
            product_code_txt=["WUPPA99P"],
            image_url_sq_s="https://www.nintendo.com.example.org/icon.png",
            image_url_h2x1_s="https://www.nintendo.com/eu/media/images/../elsewhere/banner.jpg",
        )
        self.assertFalse(self.detect(lang="es").source)
        self.assertEqual(self.mock.call_count, 2)
        self.assertFalse(artwork._image(b"<html>not an image</html>", True))

    def test_disc_header_and_wux_mapping(self):
        disc = b"WUP-P-A99P" + bytes(54)
        wud = self.root / "sample.wud"
        wud.write_bytes(disc)
        self.assertEqual(self.detect(wud).title, "Test catalog")
        wux = self.root / "sample.wux"
        head = struct.pack("<4sII4xQ8xI", b"WUX0", 0x1099D02E, 64, 64, 0)
        wux.write_bytes(head.ljust(64, b"\0") + disc)
        self.assertEqual(self.detect(wux).source, "cache")

    def test_transport_timeout_content_and_size_guards(self):
        self.fetch.stop()
        with patch("urllib.request.build_opener") as factory:
            get = factory.return_value.open
            deadline = time.monotonic() + 1
            url = _URL + "icon.png"
            self.assertFalse(artwork._fetch(url, 5, 0, lambda: False))
            self.assertFalse(artwork._fetch(url, 5, deadline, lambda: True))
            get.assert_not_called()
            for content, payload, expected in [
                ("image/png", b"abc", b"abc"),
                ("text/html", b"txt", b""),
                ("image/jpeg", b"123456", b""),
            ]:
                body = io.BytesIO(payload)
                body.status = 200
                body.headers = Message()
                body.headers["Content-Type"] = content
                get.return_value = body
                self.assertEqual(
                    artwork._fetch(url, 5, deadline, lambda: False), expected
                )
            get.side_effect = TimeoutError
            self.assertFalse(artwork._fetch(url, 5, deadline, lambda: False))
        self.assertIsNone(artwork._NoRedirect().redirect_request(None))
