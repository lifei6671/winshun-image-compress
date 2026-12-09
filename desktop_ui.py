"""Qt Quick desktop UI. Models and window state stay on the GUI thread."""
from collections import deque
from dataclasses import dataclass
from pathlib import Path
import ctypes
import json
import os
import queue
import sys
import threading
import uuid

sys.dont_write_bytecode = True
import image_engine as engine
import launcher
from PySide6.QtCore import QAbstractListModel, QModelIndex, QObject, Property, QTimer, QUrl, Qt, Signal, Slot
from PySide6.QtGui import QDesktopServices, QFont, QFontDatabase, QIcon
from PySide6.QtQml import QQmlApplicationEngine
from PySide6.QtQuick import QQuickWindow
from PySide6.QtQuickControls2 import QQuickStyle
from PySide6.QtWidgets import QApplication, QFileDialog

APP_ID = "lifei.WinShun.ImageCompress"
ROOT = Path(__file__).resolve().parent
FORMATS = ("auto", "png", "jpg", "webp", "avif", "heic", "tiff")


def application():
    app = QApplication.instance()
    if app is None:
        if os.name == "nt":
            api = ctypes.WinDLL("shell32")
            api.SetCurrentProcessExplicitAppUserModelID.argtypes = (ctypes.c_wchar_p,)
            api.SetCurrentProcessExplicitAppUserModelID.restype = ctypes.c_long
            result = api.SetCurrentProcessExplicitAppUserModelID(APP_ID)
            if result < 0:
                raise OSError("无法设置图片工具的任务栏标识")
        QQuickStyle.setStyle("Basic")
        app = QApplication(sys.argv[:1])
        app.setApplicationName("ImageCompress")
        app.setApplicationDisplayName("图片压缩与格式转换")
        app.setOrganizationName("lifei")
        app.setQuitOnLastWindowClosed(False)
        app.setWindowIcon(QIcon(str(ROOT / "assets" / "image-compress-v2.ico")))
        font_file = Path(os.environ.get("LOCALAPPDATA", "")) / "Programs/WinShun/fonts/AlibabaPuHuiTi-3-55-Regular.ttf"
        families = []
        if font_file.is_file():
            identifier = QFontDatabase.addApplicationFont(str(font_file))
            families = QFontDatabase.applicationFontFamilies(identifier)
        font = QFont(families[0] if families else "Microsoft YaHei UI")
        font.setPixelSize(14)
        app.setFont(font)
    return app


@dataclass
class Entry:
    path: Path
    state: str = "待处理"
    result: object = None
    error: str = ""


class ImageRows(QAbstractListModel):
    names = ("rowId", "fileName", "sourcePath", "beforeSize", "afterSize", "stateText", "detailText", "failed", "finished")

    def __init__(self, entries, parent):
        super().__init__(parent)
        self.entries = entries
        self.ids = []

    def roleNames(self):
        return {int(Qt.UserRole) + i + 1: name.encode() for i, name in enumerate(self.names)}

    def rowCount(self, parent=QModelIndex()):
        return 0 if parent.isValid() else len(self.ids)

    def data(self, index, role):
        if not index.isValid() or not 0 <= index.row() < len(self.ids):
            return None
        identifier = self.ids[index.row()]
        item = self.entries[identifier]
        result = item.result
        state = item.state
        if result:
            percent = result.saved / result.before * 100 if result.before else 0
            state = f"节省 {percent:.1f}%" if percent >= 0 else f"增加 {-percent:.1f}%"
        values = (identifier, item.path.name, str(item.path),
                  engine.size_text(result.before) if result else "—",
                  engine.size_text(result.after) if result else "—", state,
                  item.error or (result.note + "；" + result.output if result else str(item.path)),
                  bool(item.error), bool(result))
        offset = role - int(Qt.UserRole) - 1
        return values[offset] if 0 <= offset < len(values) else None

    def append(self, identifier):
        row = len(self.ids)
        self.beginInsertRows(QModelIndex(), row, row)
        self.ids.append(identifier)
        self.endInsertRows()

    def refresh(self, identifier):
        row = self.ids.index(identifier)
        self.dataChanged.emit(self.index(row), self.index(row))

    def clear(self):
        self.beginResetModel()
        self.ids.clear()
        self.entries.clear()
        self.endResetModel()


class ImageWindow(QObject):
    settingsChanged = Signal()
    stateChanged = Signal()
    appearanceChanged = Signal()
    selectionChanged = Signal()

    def __init__(self, directory, show=True):
        self.app = application()
        super().__init__()
        self.directory = Path(directory)
        self.entries = {}
        self.model = ImageRows(self.entries, self)
        self.pending = deque()
        self.worker = None
        self.current = None
        self.cancel = threading.Event()
        self.events = queue.Queue()
        self.closing = False
        self._mode, self._format, self._quality, self._output = "smart", "auto", 80, ""
        self._auto, self._notice = True, ""
        self.selected = set()
        self._dark = True
        self._read_appearance()
        self.qml = QQmlApplicationEngine()
        self.qml.rootContext().setContextProperty("backend", self)
        self.qml.load(str(ROOT / "ui" / "Main.qml"))
        if not self.qml.rootObjects():
            raise RuntimeError("无法加载图片工具的 Qt 界面")
        self.root = self.qml.rootObjects()[0]
        self.root.setIcon(self.app.windowIcon())
        self.root.setProperty("font", self.app.font())
        self.timer = QTimer(self)
        self.timer.timeout.connect(self.poll)
        self.timer.start(100)
        if show:
            self.root.show()
            self._caption()

    @Property(QObject, constant=True)
    def imageModel(self):
        return self.model

    @Property(str, notify=settingsChanged)
    def mode(self):
        return self._mode

    @mode.setter
    def mode(self, value):
        if value == "jpeg" and self._mode != "jpeg":
            self._quality = 90
        self._mode = value
        self.settingsChanged.emit()

    @Property(str, notify=settingsChanged)
    def outputFormat(self):
        return "jpg" if self._mode == "jpeg" else self._format

    @outputFormat.setter
    def outputFormat(self, value):
        self._format = value
        self.settingsChanged.emit()

    @Property(int, notify=settingsChanged)
    def quality(self):
        return self._quality

    @quality.setter
    def quality(self, value):
        self._quality = value
        self.settingsChanged.emit()

    @Property(str, notify=settingsChanged)
    def outputDir(self):
        return self._output

    @outputDir.setter
    def outputDir(self, value):
        self._output = value
        self.settingsChanged.emit()

    @Property(bool, notify=settingsChanged)
    def autoDrop(self):
        return self._auto

    @autoDrop.setter
    def autoDrop(self, value):
        self._auto = value
        self.settingsChanged.emit()

    @Property(bool, notify=appearanceChanged)
    def dark(self):
        return self._dark

    @Property(str, notify=stateChanged)
    def notice(self):
        return self._notice

    def _set_notice(self, text):
        self._notice = text
        self.stateChanged.emit()

    @Property(int, notify=stateChanged)
    def count(self):
        return len(self.entries)

    @Property(bool, notify=stateChanged)
    def busy(self):
        return bool(self.worker or self.pending)

    @Property(bool, notify=stateChanged)
    def canClose(self):
        return self.closing and not self.worker

    @Property("QStringList", notify=selectionChanged)
    def selectedIds(self):
        return list(self.selected)

    @Property(str, notify=stateChanged)
    def summary(self):
        results = [item.result for item in self.entries.values() if item.result]
        errors = sum(bool(item.error) for item in self.entries.values())
        parts = [f"{len(self.entries)} 张图片"]
        if results:
            saved = sum(item.saved for item in results)
            parts.extend([f"已完成 {len(results)} 张", ("节省 " if saved >= 0 else "增加 ") + engine.size_text(abs(saved))])
        if errors:
            parts.append(f"失败 {errors} 张")
        return "，".join(parts)

    def options(self, mode="current"):
        selected = self._mode if mode == "current" else mode
        options = engine.Options("lossy" if selected == "jpeg" else selected,
            "jpg" if selected == "jpeg" else (self._format if mode == "current" else "auto"),
            self._quality if mode == "current" else (90 if selected == "jpeg" else 80),
            self._output if mode == "current" else "")
        options.validate()
        return options

    @Slot("QVariantList")
    def dropUrls(self, urls):
        paths = []
        for value in urls:
            url = value if isinstance(value, QUrl) else QUrl(str(value))
            if not url.isLocalFile():
                self._set_notice("请拖入本地图片或文件夹")
                return
            paths.append(url.toLocalFile())
        self.add_paths(paths, auto=self._auto)

    def add_paths(self, paths, auto=False, mode="current"):
        if self.closing:
            return []
        try:
            options = self.options(mode)
            files = engine.collect_files(paths)
            if len(self.entries) + len(files) > 1000:
                raise engine.ImageError("每批最多 1000 张，请清空后继续")
            ids = []
            for path in files:
                identifier = uuid.uuid4().hex
                self.entries[identifier] = Entry(path, "排队中" if auto else "待处理")
                self.model.append(identifier)
                ids.append(identifier)
                if auto:
                    self.pending.append((identifier, options))
            self._set_notice("")
            return ids
        except (ValueError, OSError) as exc:
            self._set_notice(str(exc))
            return []

    @Slot()
    def pickFiles(self):
        paths, _ = QFileDialog.getOpenFileNames(None, "添加图片", "",
            "图片 (" + " ".join("*." + ext for ext in engine.EXTENSIONS) + ");;所有文件 (*)")
        if paths:
            self.add_paths(paths)

    @Slot()
    def pickFolder(self):
        path = QFileDialog.getExistingDirectory(None, "添加图片文件夹")
        if path:
            self.add_paths([path])

    @Slot()
    def pickOutput(self):
        path = QFileDialog.getExistingDirectory(None, "选择输出文件夹", self._output)
        if path:
            self.outputDir = path

    @Slot(str, bool)
    def select(self, identifier, extend=False):
        if identifier not in self.entries:
            return
        if not extend:
            self.selected = {identifier}
        elif identifier in self.selected:
            self.selected.remove(identifier)
        else:
            self.selected.add(identifier)
        self.selectionChanged.emit()
        self.show_detail(identifier)

    def show_detail(self, identifier=None):
        identifier = identifier or next(iter(self.selected), None)
        if identifier in self.entries:
            item = self.entries[identifier]
            self._set_notice(item.error or (item.result.note + "；" + item.result.output if item.result else str(item.path)))

    @Slot()
    def openFolder(self):
        identifier = next(iter(self.selected), None) or next(reversed(self.entries), None)
        if identifier:
            item = self.entries[identifier]
            path = Path(item.result.output).parent if item.result else item.path.parent
            if not QDesktopServices.openUrl(QUrl.fromLocalFile(str(path))):
                self._set_notice("无法打开输出文件夹：" + str(path))

    @Slot()
    def start(self):
        try:
            options = self.options()
        except ValueError as exc:
            self._set_notice(str(exc))
            return
        candidates = self.selected or set(self.entries)
        queued = {identifier for identifier, _ in self.pending}
        for identifier, item in self.entries.items():
            if identifier in candidates and identifier not in queued and identifier != self.current:
                item.state, item.result, item.error = "排队中", None, ""
                self.pending.append((identifier, options))
                self.model.refresh(identifier)
        self.stateChanged.emit()

    @Slot()
    def stop(self):
        self.cancel.set()
        while self.pending:
            identifier, _ = self.pending.popleft()
            self.entries[identifier].state = "已停止"
            self.model.refresh(identifier)
        self._set_notice("正在停止，将保留已完成的图片" if self.worker else "")

    @Slot()
    def clear(self):
        if self.busy:
            self._set_notice("请先停止或等待当前任务完成")
            return
        self.model.clear()
        self.selected.clear()
        self.selectionChanged.emit()
        self._set_notice("")

    def _process(self, identifier, options):
        try:
            result = engine.process_file(self.entries[identifier].path, options, self.cancel)
            self.events.put((identifier, result, ""))
        except engine.Cancelled:
            self.events.put((identifier, None, "已停止"))
        except Exception as exc:
            self.events.put((identifier, None, str(exc)))

    def poll(self):
        requests = launcher.read_requests(self.directory) if not self.closing else ()
        for request, error in requests:
            if error:
                self._set_notice(error)
                continue
            if request.get("appearance"):
                self.apply_appearance(request["appearance"])
            if request["paths"]:
                self.add_paths(request["paths"], request.get("auto", False), request["mode"])
            if not request.get("appearanceOnly"):
                if self.root.windowState() & Qt.WindowMinimized:
                    self.root.showNormal()
                else:
                    self.root.show()
                self.root.raise_()
                self.root.requestActivate()
        if self.worker and not self.worker.is_alive():
            self.worker.join()
            self.worker, self.current = None, None
        try:
            while True:
                identifier, result, error = self.events.get_nowait()
                if identifier not in self.entries:
                    continue
                item = self.entries[identifier]
                item.result, item.error = result, error
                item.state = "已完成" if result else ("已停止" if error == "已停止" else "失败")
                self.model.refresh(identifier)
                self.show_detail()
                self.stateChanged.emit()
        except queue.Empty:
            pass
        if self.closing and not self.worker:
            self.timer.stop()
            self.stateChanged.emit()
            self.root.close()
            return
        if not self.worker and self.pending:
            identifier, options = self.pending.popleft()
            self.current = identifier
            self.entries[identifier].state = "处理中"
            self.cancel.clear()
            self.model.refresh(identifier)
            self.worker = threading.Thread(target=self._process, args=(identifier, options), name="image-encoder")
            self.worker.start()
            self.stateChanged.emit()

    @Slot()
    def close(self):
        self.closing = True
        self.stop()

    def _read_appearance(self):
        try:
            appearance = json.loads((self.directory / "appearance.json").read_text(encoding="utf-8"))
            self._dark = appearance.get("theme", "dark") != "light"
        except (FileNotFoundError, ValueError, OSError, AttributeError):
            pass

    def apply_appearance(self, appearance):
        if not isinstance(appearance, dict):
            return
        self._dark = appearance.get("theme", "dark") != "light"
        self.appearanceChanged.emit()
        self.directory.mkdir(parents=True, exist_ok=True)
        target = self.directory / "appearance.json"
        temporary = target.with_suffix(".tmp")
        temporary.write_text(json.dumps({"theme": "dark" if self._dark else "light"}), encoding="utf-8")
        temporary.replace(target)
        self._caption()

    def _caption(self):
        if os.name != "nt" or not hasattr(self, "root"):
            return
        api = ctypes.WinDLL("dwmapi")
        api.DwmSetWindowAttribute.argtypes = (ctypes.c_void_p, ctypes.c_uint, ctypes.c_void_p, ctypes.c_uint)
        # Per-window Windows 11 caption colors; resizing, snapping and system buttons stay native.
        for attribute, value in ((20, int(self._dark)), (35, 0x191919 if self._dark else 0xF9F9F9),
                                 (36, 0xEEEEEE if self._dark else 0x202020)):
            number = ctypes.c_uint(value)
            api.DwmSetWindowAttribute(int(self.root.winId()), attribute, ctypes.byref(number), ctypes.sizeof(number))

    def dispose(self):
        self.timer.stop()
        self.closing = True
        self.cancel.set()
        if self.worker:
            self.worker.join()
            self.worker = None
        self.root.close()
        self.root.deleteLater()
        self.qml.deleteLater()
        self.app.processEvents()

    def run(self):
        self.root.show()
        self._caption()
        self.root.visibleChanged.connect(lambda: self.app.quit() if not self.root.isVisible() and self.closing else None)
        try:
            self.app.exec()
        finally:
            self.dispose()
