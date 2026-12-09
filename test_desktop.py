"""Desktop entry integration tests use only generated files and isolated data dirs."""
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch
import json
import os
import subprocess
import sys
import tempfile
import time
import unittest

import image_engine as engine
import launcher
import shell_menu
os.environ.setdefault('QT_QPA_PLATFORM', 'offscreen')
from desktop_ui import ImageWindow
from PySide6.QtCore import QUrl, QPoint, QPointF, QMimeData, Qt
from PySide6.QtGui import QDragEnterEvent, QDropEvent
from PySide6.QtWidgets import QApplication


class DesktopTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="图片 压缩 ")
        self.directory = Path(self.temp.name)
        self.first = self.directory / "图片 one.png"
        self.second = self.directory / "第二 张.png"
        for path, color in ((self.first, (20, 50, 180, 150)), (self.second, (70, 20, 50, 255))):
            engine.Image.new("RGBA", (120, 90), color).save(path, compress_level=0)
        self.ui = ImageWindow(self.directory / "data", show=False)
        self.ui.root.show()
        self.ui.app.processEvents()

    def tearDown(self):
        self.ui.dispose()
        self.temp.cleanup()

    def wait(self, condition, timeout=15):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            self.ui.app.processEvents()
            if condition():
                return
            time.sleep(0.01)
        self.fail("Desktop work did not finish")

    def drop(self, paths):
        mime = QMimeData()
        mime.setUrls([QUrl.fromLocalFile(str(path)) for path in paths])
        enter = QDragEnterEvent(QPointF(100, 100), Qt.CopyAction, mime, Qt.LeftButton, Qt.NoModifier)
        QApplication.sendEvent(self.ui.root, enter)
        drop = QDropEvent(QPointF(100, 100), Qt.CopyAction, mime, Qt.LeftButton, Qt.NoModifier)
        QApplication.sendEvent(self.ui.root, drop)
        self.ui.app.processEvents()
        self.assertTrue(drop.isAccepted(), "QML DropArea did not accept the native Qt file event")
    def test_native_drop_handler_auto_compresses_spaced_unicode_paths(self):
        self.drop([self.first, self.second])
        self.wait(lambda: len(self.ui.entries) == 2 and all(entry.result for entry in self.ui.entries.values()))
        for entry in self.ui.entries.values():
            self.assertLess(entry.result.after, entry.result.before)
            self.assertTrue(entry.path.is_file())
            self.assertEqual(Path(entry.result.output).parent, self.directory)
            self.assertEqual(Path(entry.result.output).name, entry.path.stem + "-compressed.png")

    def test_appearance_request_updates_qml_without_adding_files(self):
        launcher.enqueue(self.ui.directory, [], appearance={"theme": "light"}, appearance_only=True)
        self.wait(lambda: not self.ui.dark)
        self.assertEqual(self.ui.root.property("page").name(), "#f9f9f9")
        self.assertEqual(self.ui.model.rowCount(), 0)
        appearance = json.loads((self.ui.directory / "appearance.json").read_text(encoding="utf-8"))
        self.assertEqual(appearance, {"theme": "light"})
        self.ui.apply_appearance({"theme": "dark"})
        self.ui.app.processEvents()
        self.assertEqual(self.ui.root.property("page").name(), "#191919")

    def test_window_icon_identity_and_minimum_layout(self):
        from PySide6.QtCore import QObject
        import desktop_ui
        self.assertFalse(self.ui.app.windowIcon().isNull())
        self.assertFalse(self.ui.root.icon().isNull())
        self.assertEqual(self.ui.app.applicationDisplayName(), "图片压缩与格式转换")
        self.ui.root.setWidth(680)
        self.ui.root.setHeight(540)
        self.ui.app.processEvents()
        for name in ("compressionMode", "outputFormat", "outputQuality", "outputFolder", "imageList"):
            control = self.ui.root.findChild(QObject, name)
            self.assertIsNotNone(control, name)
            point = control.mapToScene(QPointF(0, 0))
            self.assertGreater(control.width(), 0)
            self.assertGreaterEqual(point.x(), 0)
            self.assertLessEqual(point.x() + control.width(), 680)
        import ctypes
        value = ctypes.c_wchar_p()
        api = ctypes.WinDLL("shell32")
        api.GetCurrentProcessExplicitAppUserModelID.argtypes = (ctypes.POINTER(ctypes.c_wchar_p),)
        api.GetCurrentProcessExplicitAppUserModelID.restype = ctypes.c_long
        self.assertEqual(api.GetCurrentProcessExplicitAppUserModelID(ctypes.byref(value)), 0)
        try:
            self.assertEqual(value.value, desktop_ui.APP_ID)
        finally:
            ole = ctypes.WinDLL("ole32")
            ole.CoTaskMemFree.argtypes = (ctypes.c_void_p,)
            ole.CoTaskMemFree(value)

    def test_dropdown_highlight_renders_with_theme_and_remains_selectable(self):
        from PySide6.QtCore import QObject
        from PySide6.QtTest import QTest
        for theme in ("dark", "light"):
            self.ui.apply_appearance({"theme": theme})
            for name in ("compressionMode", "outputFormat"):
                with self.subTest(theme=theme, control=name):
                    combo = self.ui.root.findChild(QObject, name)
                    combo.forceActiveFocus()
                    QTest.keyClick(self.ui.root, Qt.Key_Space)
                    QTest.qWait(180)
                    picture = self.ui.root.grabWindow()
                    self.assertFalse(picture.isNull())
                    scale = picture.devicePixelRatio()
                    origin = combo.mapToScene(QPointF(0, combo.height()))
                    # The first row is highlighted when the popup opens. Sample its
                    # actual rendered background and text, not the palette binding.
                    sample = picture.pixelColor(int((origin.x() + 10) * scale), int((origin.y() + 20) * scale))
                    self.assertEqual(sample.lightnessF() < 0.5, theme == "dark")
                    text_pixels = [picture.pixelColor(int((origin.x() + x) * scale), int((origin.y() + y) * scale))
                                   for x in range(12, 100) for y in range(8, 30)]
                    self.assertTrue(any(abs(pixel.lightnessF() - sample.lightnessF()) > 0.5 for pixel in text_pixels))
                    QTest.keyClick(self.ui.root, Qt.Key_Down)
                    QTest.keyClick(self.ui.root, Qt.Key_Return)
                    self.ui.app.processEvents()
                    self.assertEqual(combo.property("currentIndex"), 1)
                    if name == "compressionMode":
                        self.assertEqual(self.ui.mode, "lossless")
                        self.ui.mode = "smart"
                    else:
                        self.assertEqual(self.ui.outputFormat, "png")
                        self.ui.outputFormat = "auto"
                    self.ui.app.processEvents()

    def test_model_completion_does_not_reset_selection_or_rows(self):
        from PySide6.QtTest import QSignalSpy
        identifier = self.ui.add_paths([self.first])[0]
        self.ui.select(identifier, False)
        reset = QSignalSpy(self.ui.model.modelReset)
        changed = QSignalSpy(self.ui.model.dataChanged)
        self.ui.start()
        self.wait(lambda: self.ui.entries[identifier].result is not None)
        self.assertEqual(reset.count(), 0)
        self.assertGreater(changed.count(), 0)
        self.assertIn(identifier, self.ui.selectedIds)

    def test_disable_auto_drop_adds_without_processing(self):
        self.ui.autoDrop = False
        self.drop([self.first])
        self.assertEqual(len(self.ui.entries), 1)
        self.assertFalse(self.ui.pending)
        self.assertEqual(set(self.directory.glob("*.png")), {self.first, self.second})

    def test_quality_text_tracks_mode_even_when_value_is_unchanged(self):
        from PySide6.QtCore import QObject
        from PySide6.QtTest import QTest
        combo = self.ui.root.findChild(QObject, "compressionMode")
        spin = self.ui.root.findChild(QObject, "outputQuality")
        editor = spin.property("contentItem")
        codes = combo.property("codes").toVariant()

        def select(mode, expected_text):
            index = codes.index(mode)
            combo.setProperty("currentIndex", index)
            combo.activated.emit(index)
            self.ui.app.processEvents()
            self.assertEqual(self.ui.mode, mode)
            status = spin.findChild(QObject, "automaticQualityLabel")
            numeric = mode in ("lossy", "jpeg")
            self.assertEqual(editor.isVisible(), numeric)
            self.assertEqual(status.isVisible(), not numeric)
            self.assertEqual((editor if numeric else status).property("text"), expected_text)
            self.assertEqual(spin.property("editable"), mode in ("lossy", "jpeg"))

        select("smart", "自动")
        select("lossy", "80")
        spin.forceActiveFocus()
        QTest.keyClick(self.ui.root, Qt.Key_Up)
        self.assertEqual(self.ui.options().quality, 81)
        for mode, label in (("high", "自动"), ("extreme", "自动"), ("lossless", "—")):
            select(mode, label)
            select("lossy", "81")
        select("jpeg", "90")
        select("lossy", "90")

    def test_jpeg_preset_controls_and_drop_keep_the_queued_settings(self):
        from PySide6.QtCore import QObject
        from PySide6.QtTest import QTest
        from PIL import JpegImagePlugin
        combo = self.ui.root.findChild(QObject, "compressionMode")
        combo.forceActiveFocus()
        QTest.keyClick(self.ui.root, Qt.Key_Space)
        QTest.qWait(150)
        QTest.keyClick(self.ui.root, Qt.Key_Down)
        QTest.keyClick(self.ui.root, Qt.Key_Down)
        QTest.keyClick(self.ui.root, Qt.Key_Return)
        self.ui.app.processEvents()
        self.assertEqual(self.ui.mode, "jpeg")
        self.assertEqual(self.ui.outputFormat, "jpg")
        self.assertEqual(self.ui.quality, 90)
        self.assertFalse(self.ui.root.findChild(QObject, "outputFormat").isEnabled())
        self.assertTrue(self.ui.root.findChild(QObject, "outputQuality").isEnabled())
        self.drop([self.first])
        self.ui.mode = "lossless"
        self.ui.app.processEvents()
        self.assertEqual(self.ui.outputFormat, "auto")
        self.assertTrue(self.ui.root.findChild(QObject, "outputFormat").isEnabled())
        self.drop([self.second])
        self.wait(lambda: len(self.ui.entries) == 2 and all(entry.result for entry in self.ui.entries.values()))
        first, second = self.ui.entries.values()
        self.assertEqual(Path(first.result.output).name, self.first.stem + "-converted.jpg")
        self.assertEqual(Path(first.result.output).parent, self.directory)
        self.assertIn("90", first.result.note)
        with engine.Image.open(first.result.output) as output:
            output.load()
            self.assertEqual(output.size, (120, 90))
            self.assertEqual(JpegImagePlugin.get_sampling(output), 0)
        self.assertEqual(Path(second.result.output).suffix, ".png")

    def test_shell_jpeg_preset_does_not_use_temporary_window_settings(self):
        self.ui.mode = "lossless"
        self.ui.quality = 40
        self.ui.outputDir = str(self.directory / "custom-output")
        launcher.enqueue(self.ui.directory, [self.first], "jpeg", True)
        self.wait(lambda: len(self.ui.entries) == 1 and next(iter(self.ui.entries.values())).result is not None)
        entry = next(iter(self.ui.entries.values()))
        self.assertEqual(Path(entry.result.output).parent, self.directory)
        self.assertEqual(Path(entry.result.output).suffix, ".jpg")
        self.assertIn("90", entry.result.note)
        self.assertEqual(self.ui.mode, "lossless")

    def test_shell_multi_invocations_share_queue_and_keep_lossless_pixels(self):
        for path in (self.first, self.second):
            launcher.enqueue(self.ui.directory, [path], "lossless", True)
        self.wait(lambda: len(self.ui.entries) == 2 and all(entry.result for entry in self.ui.entries.values()))
        self.assertEqual(list((self.ui.directory / "inbox").glob("*.json")), [])
        for entry in self.ui.entries.values():
            with engine.Image.open(entry.path) as source, engine.Image.open(entry.result.output) as output:
                self.assertEqual(source.tobytes(), output.tobytes())

    def test_drop_while_busy_is_queued(self):
        self.drop([self.first])
        self.wait(lambda: self.ui.worker is not None or any(entry.result for entry in self.ui.entries.values()))
        self.drop([self.second])
        self.wait(lambda: len(self.ui.entries) == 2 and all(entry.result for entry in self.ui.entries.values()))

    def test_stop_cancels_pending_without_writing(self):
        self.drop([self.first, self.second])
        self.ui.stop()
        self.assertFalse(self.ui.pending)
        self.assertEqual(set(self.directory.glob("*.png")), {self.first, self.second})

    def test_invalid_drop_and_readonly_target_are_visible(self):
        self.drop([self.directory / "missing.png"])
        self.assertIn("不存在", self.ui.notice)
        self.ui.outputDir = str(self.first)
        self.drop([self.first])
        self.wait(lambda: any(entry.error for entry in self.ui.entries.values()))
        self.assertEqual(next(iter(self.ui.entries.values())).state, "失败")

    def test_shell_open_only_adds_without_autostart(self):
        launcher.enqueue(self.ui.directory, [self.first], "current", False)
        self.wait(lambda: len(self.ui.entries) == 1)
        self.assertFalse(self.ui.pending)
        self.assertEqual(set(self.directory.glob("*.png")), {self.first, self.second})

    def test_closing_window_leaves_new_shell_request_for_next_owner(self):
        class BusyWorker:
            def is_alive(self):
                return True
        request = launcher.enqueue(self.ui.directory, [self.second], "lossless", True)
        self.ui.closing = True
        self.ui.worker = BusyWorker()
        self.ui.poll()
        self.assertTrue(request.is_file())
        self.assertFalse(self.ui.entries)
        self.ui.worker = None
        self.ui.closing = False

    def test_completion_after_queue_empty_check_cannot_break_clear(self):
        identifier = self.ui.add_paths([self.first])[0]
        events = self.ui.events

        class FinishingWorker:
            def is_alive(self):
                events.put((identifier, None, "模拟处理完成"))
                return False
            def join(self):
                pass
        self.ui.worker = FinishingWorker()
        self.ui.current = identifier
        self.ui.poll()
        self.assertTrue(self.ui.events.empty())
        self.assertEqual(self.ui.entries[identifier].error, "模拟处理完成")
        self.ui.clear()
        self.ui.poll()
        self.assertFalse(self.ui.entries)


class EntryTests(unittest.TestCase):
    def test_launcher_takes_over_when_closing_owner_releases_mutex(self):
        with tempfile.TemporaryDirectory() as directory:
            request = launcher.enqueue(directory, ["pending.png"], "lossless", True)
            old = SimpleNamespace(existing=True, close=lambda: None)
            new = SimpleNamespace(existing=False, close=lambda: None)
            with patch("launcher.InstanceLock", side_effect=[old, new]), patch("launcher.time.sleep"):
                acquired = launcher.acquire_for_request(directory, request)
            self.assertIs(acquired, new)
            self.assertTrue(request.exists())

    def test_mutex_is_shared_across_processes(self):
        with tempfile.TemporaryDirectory() as directory:
            lock = launcher.InstanceLock(directory)
            self.assertFalse(lock.existing)
            try:
                script = "import launcher; lock=launcher.InstanceLock(" + repr(directory) + ");print(lock.existing);lock.close()"
                run = subprocess.run([sys.executable, "-B", "-c", script], cwd=launcher.ROOT, capture_output=True, timeout=10)
                self.assertEqual(run.stdout.strip(), b"True", run.stderr)
            finally:
                lock.close()
            replacement = launcher.InstanceLock(directory)
            self.assertFalse(replacement.existing)
            replacement.close()

    def test_shell_commands_quote_paths_and_use_document_selection(self):
        command = shell_menu.command("lossless", True)
        self.assertIn('--mode lossless', command)
        self.assertIn('--auto', command)
        self.assertTrue(command.endswith(' -- "%1"'))
        self.assertIn('pythonw.exe', command)

    def test_invalid_inbox_does_not_block_later_requests(self):
        with tempfile.TemporaryDirectory() as directory:
            first = launcher.enqueue(directory, [], "current")
            first.write_text("broken json", encoding="utf-8")
            launcher.enqueue(directory, ["valid.png"], "lossy", True)
            results = list(launcher.read_requests(directory))
            self.assertEqual(len(results), 2)
            self.assertEqual(sum(request is not None for request, _ in results), 1)
            self.assertFalse(list((Path(directory) / "inbox").glob("*.json")))

    def test_winshun_action_launches_selected_files(self):
        import main
        import winshun
        with patch("main.launcher.launch") as launch:
            main.action(winshun.ActionRequest(trigger="files", files=["C:\\图片 one.png", "C:\\图二.png"]),
                        SimpleNamespace(data_dir="C:\\image-data"))
        self.assertEqual(launch.call_args.args[0], ["C:\\图片 one.png", "C:\\图二.png"])


if __name__ == "__main__":
    unittest.main(verbosity=2)

