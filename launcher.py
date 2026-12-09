"""One desktop window shared by WinShun, Explorer verbs and drop requests."""
from pathlib import Path
import ctypes
from ctypes import wintypes
import hashlib
import json
import os
import subprocess
import sys
import time
import uuid

ROOT = Path(__file__).resolve().parent


def data_dir():
    return Path(os.environ.get("WS_DATA_DIR") or ROOT.with_name(ROOT.name + ".data"))


def python_windowless():
    candidate = Path(sys.executable).with_name("pythonw.exe")
    return str(candidate if candidate.is_file() else Path(sys.executable))


def launch(paths=(), mode="current", auto=False, directory=None, appearance=None):
    command = [python_windowless(), "-B", str(ROOT / "launcher.py"), "--mode", mode]
    if auto:
        command.append("--auto")
    if appearance:
        command += ["--appearance", json.dumps(appearance)]
    command += ["--data-dir", str(directory or data_dir()), "--", *map(str, paths)]
    return subprocess.Popen(command, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))


def enqueue(directory, paths, mode="current", auto=False, appearance=None, appearance_only=False):
    directory = Path(directory)
    inbox = directory / "inbox"
    inbox.mkdir(parents=True, exist_ok=True)
    name = uuid.uuid4().hex
    temporary = inbox / (name + ".tmp")
    target = inbox / (name + ".json")
    try:
        temporary.write_text(json.dumps({"paths": list(map(str, paths)), "mode": mode,
            "auto": bool(auto), "created": time.time(), "appearance": appearance,
            "appearanceOnly": bool(appearance_only)}, ensure_ascii=False), encoding="utf-8")
        temporary.replace(target)
    finally:
        temporary.unlink(missing_ok=True)
    return target


def read_requests(directory):
    inbox = Path(directory) / "inbox"
    if not inbox.exists():
        return
    for path in sorted(inbox.glob("*.json"), key=lambda p: p.stat().st_mtime_ns):
        try:
            request = json.loads(path.read_text(encoding="utf-8"))
            if not isinstance(request, dict) or request.get("mode") not in ("current", "smart", "lossy", "lossless", "jpeg"):
                raise ValueError("无效的图片处理请求")
            paths = request.get("paths")
            if not isinstance(paths, list) or any(not isinstance(value, str) for value in paths):
                raise ValueError("图片路径必须为字符串列表")
            if time.time() - float(request.get("created", 0)) > 300:
                raise ValueError("图片处理请求已过期，请重新选择图片")
            yield request, None
        except (ValueError, TypeError, OSError) as exc:
            yield None, str(exc)
        finally:
            path.unlink(missing_ok=True)


class InstanceLock:
    def __init__(self, directory):
        self.api = ctypes.WinDLL("kernel32", use_last_error=True)
        self.api.CreateMutexW.argtypes = (ctypes.c_void_p, wintypes.BOOL, wintypes.LPCWSTR)
        self.api.CreateMutexW.restype = wintypes.HANDLE
        self.api.CloseHandle.argtypes = (wintypes.HANDLE,)
        self.api.CloseHandle.restype = wintypes.BOOL
        identity = hashlib.sha256(str(Path(directory).resolve()).casefold().encode()).hexdigest()[:24]
        ctypes.set_last_error(0)
        self.handle = self.api.CreateMutexW(None, False, "Local\\LifeiImageCompress-" + identity)
        if not self.handle:
            raise ctypes.WinError(ctypes.get_last_error())
        self.existing = ctypes.get_last_error() == 183

    def close(self):
        if self.handle:
            self.api.CloseHandle(self.handle)
            self.handle = None


def acquire_for_request(directory, request_file, timeout=65):
    """Wait for acknowledgement or take ownership if the previous window exits."""
    deadline = time.monotonic() + timeout
    while request_file.exists():
        lock = InstanceLock(directory)
        if not lock.existing:
            return lock
        lock.close()
        if time.monotonic() >= deadline:
            request_file.unlink(missing_ok=True)
            raise TimeoutError("图片工具正在关闭或无法响应，请稍后重试")
        time.sleep(0.1)
    return None


def update_appearance(directory, appearance):
    lock = InstanceLock(directory)
    try:
        if lock.existing:
            enqueue(directory, [], appearance=appearance, appearance_only=True)
    finally:
        lock.close()


def main(argv=None):
    import argparse
    parser = argparse.ArgumentParser()
    parser.add_argument("--mode", choices=("current", "smart", "lossy", "lossless", "jpeg"), default="current")
    parser.add_argument("--auto", action="store_true")
    parser.add_argument("--appearance", type=json.loads)
    parser.add_argument("--data-dir", type=Path, default=data_dir())
    parser.add_argument("paths", nargs="*")
    args = parser.parse_args(argv)
    request_file = enqueue(args.data_dir, args.paths, args.mode, args.auto, args.appearance)
    lock = None
    try:
        lock = acquire_for_request(args.data_dir, request_file)
        if lock is None:
            return 0
        from desktop_ui import ImageWindow
        window = ImageWindow(args.data_dir)
        window.run()
        return 0
    except Exception:
        import traceback
        error = traceback.format_exc()
        args.data_dir.mkdir(parents=True, exist_ok=True)
        (args.data_dir / "startup-error.log").write_text(error, encoding="utf-8")
        request_file.unlink(missing_ok=True)
        api = ctypes.WinDLL("user32")
        api.MessageBoxW.argtypes = (ctypes.c_void_p, ctypes.c_wchar_p, ctypes.c_wchar_p, ctypes.c_uint)
        api.MessageBoxW(None, "请查看：" + str(args.data_dir / "startup-error.log"), "图片压缩启动失败", 0x10)
        return 1
    finally:
        if lock is not None:
            lock.close()


if __name__ == "__main__":
    sys.dont_write_bytecode = True
    raise SystemExit(main())
