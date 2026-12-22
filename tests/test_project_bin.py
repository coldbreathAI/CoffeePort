"""Reversible project removal. Every path belongs to an isolated test workspace."""

import os
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from core import build, library, pipeline, project_bin, review

if __package__:
    from .test_pipeline import demo, fixture
else:
    from test_pipeline import demo, fixture


def directory_link(target, link):
    if os.name == "nt":
        import _winapi

        try:
            _winapi.CreateJunction(str(target), str(link))
        except PermissionError as exc:
            raise unittest.SkipTest(
                "This account cannot create NTFS junctions"
            ) from exc
    else:
        link.symlink_to(target, target_is_directory=True)


class ProjectBin(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        self.workspace = self.root / "Build Ω"
        self.source = self.root / "fixture.wua"
        self.source.write_bytes(fixture())
        pipeline.process(self.source, self.workspace, "prepare", log=lambda _: None)
        self.path, self.data = next(
            (p, d) for p, d in review.projects(self.workspace) if d["kind"] == "base"
        )

    def remove(self):
        return project_bin.remove(self.workspace, self.path, self.data)

    def test_round_trip_preserves_data_exports_and_siblings(self):
        package = self.path / "Switch2" / "Example-Switch2-1.0-completo-privado.zip"
        package.parent.mkdir()
        package.write_bytes(b"packaged data")
        exported = self.root / "export.zip"
        try:
            os.link(package, exported)
        except PermissionError:
            exported.write_bytes(package.read_bytes())
        linked = package.samefile(exported)
        save = self.workspace / "saves" / "keep.dat"
        save.parent.mkdir()
        save.write_bytes(b"unrelated file")
        (self.path / "Report.html").write_bytes(b"additional report")
        original = {
            p: p.read_bytes()
            for p in self.root.rglob("*")
            if p.is_file() and not p.name.startswith("Biblioteca.")
        }
        deleted = self.remove()
        self.assertFalse(self.path.exists())
        self.assertEqual(len(list(review.projects(self.workspace))), 1)
        self.assertEqual(
            next(iter(build.read(self.workspace / "Biblioteca.json").values()))[0][
                "kind"
            ],
            "dlc",
        )
        self.assertNotIn(
            self.path.name, (self.workspace / "Biblioteca.html").read_text("utf-8")
        )
        self.assertEqual(exported.samefile(deleted / "Switch2" / package.name), linked)
        for p, content in original.items():
            actual = (
                deleted / p.relative_to(self.path) if p.is_relative_to(self.path) else p
            )
            self.assertEqual(actual.read_bytes(), content)
        [(item, meta, _, name)] = list(project_bin.deleted(self.workspace))
        self.assertEqual(name, self.path.name)
        self.assertEqual(project_bin.checked_folder(self.workspace, item, meta), item)
        self.assertEqual(project_bin.restore(self.workspace, item, meta), self.path)
        self.assertEqual(list(project_bin.deleted(self.workspace)), [])
        self.assertEqual(len(list(review.projects(self.workspace))), 2)
        for p, content in original.items():
            self.assertEqual(p.read_bytes(), content)

    def test_remove_real_generated_code_and_build_again_without_overwriting(self):
        source = self.root / "module.rpx"
        source.write_bytes(demo())
        [report] = pipeline.process(source, self.workspace, "c", log=lambda _: None)
        path, meta = report.parent, build.read(report.with_name("manifest.json"))
        deleted = project_bin.remove(self.workspace, path, meta)
        self.assertTrue((deleted / "Codigo" / "translation.json").exists())
        [again] = pipeline.process(
            source, self.workspace, "prepare", log=lambda _: None
        )
        self.assertEqual(again, report)
        self.assertFalse((again.parent / "Codigo").exists())
        with self.assertRaises(project_bin.Conflict):
            project_bin.restore(self.workspace, deleted, meta)
        self.assertTrue(again.exists())
        self.assertTrue((deleted / "Codigo" / "translation.json").exists())
        self.assertEqual(source.read_bytes(), demo())

    def test_only_selected_revision_moves(self):
        for suffix in ("-port02", "-port03", "-port03-r0123456789ab", "-port04", "-port04-r111111111111"):
            alternate = self.path.with_name(self.path.name + suffix)
            alternate.mkdir()
            build.store(alternate / "manifest.json", self.data)
            (alternate / "Informe.html").write_bytes(b"fixture")
        self.assertEqual(len(list(review.projects(self.workspace))), 7)
        project_bin.remove(self.workspace, alternate, self.data)
        self.assertEqual(len(list(review.projects(self.workspace))), 6)
        self.assertTrue(self.path.exists())
        self.assertFalse(alternate.exists())
        self.assertIsNone(project_bin.PROJECT.fullmatch(self.path.name + "-port05"))

    def test_refuse_arbitrary_directories_changed_manifests_and_hidden_sources(self):
        for location in (
            self.root,
            self.workspace,
            self.workspace / "Datos",
            self.path / ".." / self.path.name,
        ):
            with self.subTest(location=location), self.assertRaises(project_bin.Unsafe):
                project_bin.remove(self.workspace, location, self.data)
        for key, value in (
            ("data_path", "Codigo"),
            ("title_id", "0" * 16),
            ("version", 99),
            ("source_policy", []),
            ("modules", [1]),
        ):
            altered = self.data | {key: value}
            build.store(self.path / "manifest.json", altered)
            with self.subTest(key=key), self.assertRaises(project_bin.Unsafe):
                project_bin.remove(self.workspace, self.path, altered)
        build.store(self.path / "manifest.json", self.data | {"title": "Changed"})
        with self.assertRaises(project_bin.Unsafe):
            self.remove()
        self.assertTrue(self.path.exists())

    def test_never_take_unknown_files_or_staging_directories(self):
        for name in (
            "notes.txt",
            "save/main.dat",
            "Codigo/own.c",
            "Switch2/save/slot.dat",
        ):
            user = self.path / name
            user.parent.mkdir(parents=True, exist_ok=True)
            user.write_bytes(b"untouched")
            with self.subTest(name=name), self.assertRaises(project_bin.Unsafe):
                self.remove()
            self.assertEqual(user.read_bytes(), b"untouched")
            user.unlink()
            if user.parent != self.path:
                user.parent.rmdir()
        stage = self.path / ".arm64-in-use"
        stage.mkdir()
        with self.assertRaises(project_bin.Busy):
            self.remove()
        stage.rmdir()
        self.assertTrue(self.path.exists())

    def test_active_build_refuses_move_and_releases_lock_after_exception(self):
        with (
            self.assertRaisesRegex(RuntimeError, "synthetic"),
            project_bin.building(self.workspace),
        ):
            with self.assertRaises(project_bin.Busy):
                self.remove()
            with project_bin.building(self.workspace):
                self.assertTrue(self.path.exists())
            raise RuntimeError("synthetic")
        deleted = self.remove()
        with project_bin.building(self.workspace), self.assertRaises(project_bin.Busy):
            project_bin.restore(self.workspace, deleted, self.data)

    def test_refuse_linked_subtree_or_bin(self):
        remote = self.root / "elsewhere"
        remote.mkdir()
        (remote / "keep").write_bytes(b"protected")
        code = self.path / "Codigo"
        directory_link(remote, code)
        with self.assertRaises(project_bin.Unsafe):
            self.remove()
        if os.name == "nt":
            code.rmdir()
        else:
            code.unlink()
        bin_root = self.workspace / project_bin.REMOVED
        if bin_root.exists():
            bin_root.rmdir()
        directory_link(remote, bin_root)
        with self.assertRaises(project_bin.Unsafe):
            self.remove()
        self.assertEqual(list(project_bin.deleted(self.workspace)), [])
        self.assertEqual([p.name for p in remote.iterdir()], ["keep"])
        self.assertTrue(self.path.exists())

    def test_refuse_linked_active_root_and_linked_restore_target(self):
        actual = self.workspace / "real projects"
        active = self.path.parent
        active.rename(actual)
        directory_link(actual, active)
        self.assertEqual(list(review.projects(self.workspace)), [])
        with self.assertRaises(project_bin.Unsafe):
            self.remove()
        if os.name == "nt":
            active.rmdir()
        else:
            active.unlink()
        actual.rename(active)
        deleted = self.remove()
        elsewhere = self.root / "elsewhere"
        elsewhere.mkdir()
        directory_link(elsewhere, self.path)
        with self.assertRaises(project_bin.Conflict):
            project_bin.restore(self.workspace, deleted, self.data)
        self.assertTrue(deleted.exists())
        self.assertEqual(list(elsewhere.iterdir()), [])

    def test_failed_rename_and_index_refresh_have_distinct_outcomes(self):
        with (
            patch.object(Path, "rename", side_effect=PermissionError),
            self.assertRaises(PermissionError),
        ):
            self.remove()
        self.assertTrue(self.path.exists())
        self.assertEqual(list(project_bin.deleted(self.workspace)), [])
        with (
            patch.object(library, "update", side_effect=PermissionError),
            self.assertRaises(project_bin.IndexFailure),
        ):
            self.remove()
        [(deleted, data, _, _)] = list(project_bin.deleted(self.workspace))
        self.assertFalse(self.path.exists())
        project_bin.restore(self.workspace, deleted, data)
        self.assertTrue(self.path.exists())
