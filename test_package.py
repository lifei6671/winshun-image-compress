"""Checks for the store size gate, wheel selection, and reproducible runtime manifests."""
import base64
import csv
import hashlib
import io
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
import zipfile

from tools import build_package as pack


class PackageTests(unittest.TestCase):
    def test_each_store_limit(self):
        caps = [pack.MAX_PACKAGE, pack.MAX_UNPACKED, pack.MAX_FILE]
        pack.check_sizes(*caps)
        for index in range(3):
            invalid = caps.copy()
            invalid[index] += 1
            with self.subTest(index=index), self.assertRaises(ValueError):
                pack.check_sizes(*invalid)

    def test_runtime_file_policy(self):
        config = json.loads((pack.ROOT / "tools/runtime-files.json").read_text(encoding="utf-8"))
        for path in ("PySide6/QtWidgets.pyd", "PySide6/Qt6Quick.dll", "PySide6/opengl32sw.dll",
                     "PySide6/plugins/platforms/qwindows.dll", "PySide6/plugins/imageformats/qico.dll",
                     "PySide6/qml/QtQuick/Controls/Basic/qmldir", "shiboken6/Shiboken.pyd",
                     "pyside6_essentials-6.12.1.dist-info/licenses/LicenseRef-Qt-Commercial.txt"):
            with self.subTest(required=path):
                self.assertEqual(pack.runtime_member(path, config), path)
        for path in ("PySide6/designer.exe", "PySide6/QtDesigner.pyd", "PySide6/include/QtCore/file.h",
                     "PySide6/qml/QtQuick/VirtualKeyboard/qmldir", "PySide6/qml/QtQuick/Controls/Fusion/qmldir",
                     "shiboken6/include/example.h", "pyside6_essentials-6.12.1.dist-info/entry_points.txt"):
            with self.subTest(omitted=path):
                self.assertIsNone(pack.runtime_member(path, config))
        source = "pillow_heif-1.9.0.data/platlib/libheif.dll"
        self.assertEqual(pack.runtime_member(source, config), "libheif.dll")

    def test_archive_audit_and_rebuild(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / "tools").mkdir()
            (root / "tools/native-lock.json").write_text('{"files":{}}', encoding="utf-8")
            (root / "main.py").write_bytes(b"# executable source\n")
            wheel = root / "example-1-py3-none-any.whl"
            with zipfile.ZipFile(wheel, "w") as z:
                z.writestr("example.py", b"import sys\n")
                z.writestr("example-1.dist-info/licenses/COPYING", b"notice")
                z.writestr("example-1.dist-info/RECORD", b"original RECORD")
            digest = hashlib.sha256(wheel.read_bytes()).hexdigest()
            lock = root / "requirements-win-x64.lock"
            lock.write_text(f"example==1 --hash=sha256:{digest}\n", encoding="utf-8")
            config = dict(application=["main.py"], pyside6=[], qml_modules=[], shiboken6=[], vc_runtime=[])
            with patch.object(pack, "ROOT", root):
                selected = pack.locked_wheels(root)
                self.assertEqual(selected, {wheel: digest})
                for output in ("a.zip", "b.zip"):
                    pack.write_archive(root/output, selected, config)
                self.assertEqual((root/"a.zip").read_bytes(), (root/"b.zip").read_bytes())
                with zipfile.ZipFile(root/"a.zip") as z:
                    manifest = json.loads(z.read(pack.CONTENTS))
                    self.assertEqual(manifest["wheels"], {wheel.name: digest})
                    self.assertEqual(set(manifest["files"]) | {pack.CONTENTS}, set(z.namelist()))
                    for path, expected in manifest["files"].items():
                        self.assertEqual(hashlib.sha256(z.read(path)).hexdigest(), expected)
                    name = "example-1.dist-info/RECORD"
                    rows = list(csv.reader(io.StringIO(z.read("vendor/"+name).decode())))
                    self.assertIn([name, "", ""], rows)
                    for path, encoded, length in rows:
                        if path != name:
                            data = z.read("vendor/"+path)
                            comparable = base64.urlsafe_b64encode(hashlib.sha256(data).digest()).decode().rstrip("=")
                            self.assertEqual((encoded, length), ("sha256="+comparable, str(len(data))))
                wheel.write_bytes(b"changed")
                with self.assertRaisesRegex(ValueError, "哈希"):
                    pack.locked_wheels(root)


if __name__ == "__main__":
    unittest.main()

