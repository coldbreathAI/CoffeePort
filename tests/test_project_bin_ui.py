"""Exercise the actual library controls and local confirmation dialogs."""

import os
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")

from PySide6.QtCore import Qt, QTimer
from PySide6.QtTest import QTest
from PySide6.QtWidgets import QApplication, QListWidget, QMenu, QMessageBox, QPushButton

from core import build, pipeline, project_bin, review
from gui import Studio

if __package__:
    from .test_pipeline import fixture
else:
    from test_pipeline import fixture


class ProjectControls(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.app = QApplication.instance() or QApplication([])

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        root = Path(temp.name).resolve()
        source = root / "synthetic.wua"
        source.write_bytes(fixture())
        self.output = root / "Workspace"
        pipeline.process(source, self.output, "prepare", log=lambda _: None)
        self.path, self.data = next(
            (p, d) for p, d in review.projects(self.output) if d["kind"] == "base"
        )
        conf = root / "settings.json"
        build.store(conf, {"output": str(self.output), "artwork": False})
        self.win = Studio(config=conf)
        self.addCleanup(self.win.deleteLater)
        self.addCleanup(self.win.close)
        self.win.setAttribute(Qt.WA_DontShowOnScreen, True)
        self.win.resize(820, 525)
        self.win.show()
        self.app.processEvents()

    def modal(self, trigger, respond):
        failures = []

        def run():
            dialog = self.app.activeModalWidget()
            try:
                self.assertIsNotNone(dialog)
                self.assertFalse(dialog.grab().isNull())
                respond(dialog)
            except (AssertionError, AttributeError, RuntimeError, StopIteration) as exc:
                failures.append(exc)
            finally:
                if dialog and dialog.isVisible():
                    dialog.reject()

        QTimer.singleShot(0, run)
        trigger()
        self.app.processEvents()
        if failures:
            raise failures[0]

    def test_confirm_cancel_delete_and_restore(self):
        for lang, delete, remove, cancel, undo in (
            ("en", "Delete project…", "Delete project", "Cancel", "Restore"),
            ("es", "Eliminar proyecto…", "Eliminar proyecto", "Cancelar", "Restaurar"),
        ):
            with self.subTest(lang=lang):
                w = self.win
                w.change_lang(lang)
                w.show_project(self.path, self.data)
                action = next(
                    b
                    for b in w.centralWidget().findChildren(QPushButton)
                    if b.text() == delete
                )

                def reject(dialog, cancel=cancel):
                    self.assertEqual(dialog.defaultButton().text(), cancel)
                    self.assertFalse(dialog.checkBox().isChecked())
                    self.assertIn(self.path.name, dialog.informativeText())
                    self.assertEqual(dialog.textFormat(), Qt.PlainText)
                    QTest.keyClick(dialog, Qt.Key_Escape)

                self.modal(action.click, reject)
                self.assertTrue(self.path.is_dir())
                self.assertEqual(w.page, "detail")
                w.navigate("library")
                w.project_menu(w.library_view.grid, self.path, self.data)
                menu = next(m for m in w.findChildren(QMenu) if m.isVisible())
                item = next(a for a in menu.actions() if a.text() == delete)
                menu.hide()

                def accept(dialog, remove=remove):
                    self.assertIsInstance(dialog, QMessageBox)
                    next(b for b in dialog.buttons() if b.text() == remove).click()

                self.modal(item.trigger, accept)
                self.assertEqual(w.page, "library")
                self.assertIsNone(w.selected)
                self.assertFalse(self.path.exists())
                self.assertEqual(len(w.library_view.rows), 1)
                self.assertEqual(w.scroll.horizontalScrollBar().maximum(), 0)
                deleted = next(
                    b
                    for b in w.centralWidget().findChildren(QPushButton)
                    if b.text() in ("Deleted projects", "Proyectos eliminados")
                )
                self.assertTrue(deleted.isVisible())

                def restore(dialog, undo=undo):
                    records = dialog.findChild(QListWidget)
                    self.assertEqual(records.count(), 1)
                    self.assertIn(self.path.name, records.item(0).text())
                    next(
                        b for b in dialog.findChildren(QPushButton) if b.text() == undo
                    ).click()

                self.modal(deleted.click, restore)
                self.assertTrue(self.path.is_dir())
                self.assertEqual(len(w.library_view.rows), 2)
                self.assertEqual(list(project_bin.deleted(self.output)), [])

    def test_fresh_build_selects_new_revision_without_running_it(self):
        def choose(dialog):
            dialog.checkBox().setChecked(True)
            next(b for b in dialog.buttons() if b.text() == "Delete project").click()

        self.modal(lambda: self.win.delete_project(self.path, self.data), choose)
        self.assertFalse(self.path.exists())
        self.assertEqual(self.win.page, "home")
        self.assertEqual(self.win.pending_mode, "rebuild")
        source = (self.path / self.data["data_path"]).resolve()
        self.assertEqual(self.win.pending, [source])
        self.assertTrue((source / "code/main.rpx").exists())
        self.assertIsNone(self.win.worker)

    def test_busy_or_switched_workspace_does_not_move_project(self):
        with patch.object(self.win, "worker", object()):
            self.win.delete_project(self.path, self.data)
            self.assertFalse(self.win.move_project(self.path, self.data, restore=False))
        with project_bin.building(self.output), patch.object(self.win, "warn") as warn:
            self.assertFalse(self.win.move_project(self.path, self.data, restore=False))
            warn.assert_called_once()
        with patch.object(self.win, "warn") as warn:
            self.win.output = self.output.parent
            self.assertFalse(self.win.move_project(self.path, self.data, restore=False))
            warn.assert_called_once()
        self.assertTrue(self.path.is_dir())
