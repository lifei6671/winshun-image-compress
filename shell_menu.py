"""Per-user Explorer verbs; does not change default file associations."""
from pathlib import Path
import ctypes
import json
import subprocess
import sys
import winreg
import launcher

EXTENSIONS = ("png", "jpg", "jpeg", "jfif", "webp", "avif", "heic", "heif", "bmp", "tif", "tiff", "gif", "ico")
BASE = r"Software\Classes\lifei.image-compress"
OWNER = str(launcher.ROOT)
VERBS = (("01-lossless", "无损压缩图片", "lossless", True),
         ("02-lossy", "智能压缩图片", "smart", True),
         ("02-jpeg", "转为高质量 JPEG", "jpeg", True),
         ("03-open", "图片压缩与格式转换…", "current", False))


def menu_keys():
    return [rf"Software\Classes\SystemFileAssociations\.{ext}\shell\Lifei.ImageCompress" for ext in EXTENSIONS]


def command(mode, auto):
    args = [launcher.python_windowless(), "-B", str(launcher.ROOT / "launcher.py"),
            "--mode", mode, "--data-dir", str(launcher.data_dir())]
    if auto:
        args.append("--auto")
    return subprocess.list2cmdline(args) + ' -- "%1"'


def _set(path, values):
    with winreg.CreateKeyEx(winreg.HKEY_CURRENT_USER, path, 0, winreg.KEY_WRITE) as key:
        for name, value in values.items():
            winreg.SetValueEx(key, name, 0, winreg.REG_SZ, str(value))


def _check_owner(path):
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, path) as key:
            owner = winreg.QueryValueEx(key, "ImageCompressOwner")[0]
            if owner != OWNER:
                raise ValueError("右键菜单位置已被其他安装使用：" + path)
    except FileNotFoundError:
        # Missing owner on an existing key must not silently claim unrelated work.
        try:
            with winreg.OpenKey(winreg.HKEY_CURRENT_USER, path):
                pass
        except FileNotFoundError:
            return
        raise ValueError("已有同名菜单且来源不明，未修改：" + path)


def install():
    for path in [BASE, *menu_keys()]:
        _check_owner(path)
    _set(BASE, {"ImageCompressOwner": OWNER})
    for identifier, title, mode, auto in VERBS:
        path = BASE + "\\shell\\" + identifier
        _set(path, {"MUIVerb": title, "MultiSelectModel": "Document"})
        _set(path + "\\command", {"": command(mode, auto)})
    for path in menu_keys():
        _set(path, {"MUIVerb": "图片压缩", "ExtendedSubCommandsKey": "lifei.image-compress",
                    "ImageCompressOwner": OWNER, "MultiSelectModel": "Document",
                    "Icon": str(launcher.ROOT / "assets" / "image-compress-v2.ico")})
    _notify()


def _delete_tree(path):
    with winreg.OpenKey(winreg.HKEY_CURRENT_USER, path, 0, winreg.KEY_READ | winreg.KEY_WRITE) as key:
        while True:
            try:
                child = winreg.EnumKey(key, 0)
            except OSError as exc:
                if exc.winerror == 259:
                    break
                raise
            _delete_tree(path + "\\" + child)
    winreg.DeleteKey(winreg.HKEY_CURRENT_USER, path)


def uninstall():
    for path in [*menu_keys(), BASE]:
        try:
            with winreg.OpenKey(winreg.HKEY_CURRENT_USER, path):
                pass
        except FileNotFoundError:
            continue
        _check_owner(path)
        _delete_tree(path)
    _notify()


def _notify():
    ctypes.windll.shell32.SHChangeNotify(0x08000000, 0, None, None)


if __name__ == "__main__":
    action = sys.argv[1] if len(sys.argv) == 2 else "status"
    if action == "install":
        install()
        print("已安装图片右键菜单（当前用户）")
    elif action == "uninstall":
        uninstall()
        print("已移除图片右键菜单")
    elif action == "status":
        print(json.dumps({"root": BASE, "verbs": [command(mode, auto) for _, _, mode, auto in VERBS]}, ensure_ascii=False))
    else:
        raise SystemExit("用法：python shell_menu.py install|uninstall|status")
