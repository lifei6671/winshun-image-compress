"""Verify the portable ZIP in isolated and relocated directories, without a WinShun runtime."""
import argparse
import ctypes
from ctypes import wintypes
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import shutil
import subprocess
import tempfile
import time
import zipfile

from verify_package import fixture, smoke_svg


def clean_environment(work):
    env = {k:v for k,v in os.environ.items() if not k.upper().startswith(("QT_","QML","PYTHON","WS_","QSG_"))}
    system = Path(os.environ["SystemRoot"])
    env["PATH"] = os.pathsep.join((str(system/"System32"), str(system)))
    env.update(QT_QPA_PLATFORM="windows", QT_QUICK_BACKEND="software")
    # Deliberately invalid host hints must not override portable paths.
    env["WS_QT_DIR"] = str(work/"not-a-host")
    env["WS_DATA_DIR"] = str(work/"not-plugin-data")
    return env


def loaded_modules(pid):
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    psapi = ctypes.WinDLL("psapi", use_last_error=True)
    kernel.OpenProcess.argtypes = (wintypes.DWORD,wintypes.BOOL,wintypes.DWORD)
    kernel.OpenProcess.restype = wintypes.HANDLE
    kernel.CloseHandle.argtypes = (wintypes.HANDLE,)
    psapi.EnumProcessModulesEx.argtypes = (wintypes.HANDLE,ctypes.POINTER(wintypes.HMODULE),wintypes.DWORD,ctypes.POINTER(wintypes.DWORD),wintypes.DWORD)
    psapi.GetModuleFileNameExW.argtypes = (wintypes.HANDLE,wintypes.HMODULE,wintypes.LPWSTR,wintypes.DWORD)
    handle = kernel.OpenProcess(0x0410, False, pid)
    if not handle:
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        modules = (wintypes.HMODULE*2048)()
        count = wintypes.DWORD()
        if not psapi.EnumProcessModulesEx(handle,modules,ctypes.sizeof(modules),ctypes.byref(count),3):
            raise ctypes.WinError(ctypes.get_last_error())
        result = []
        for module in modules[:count.value//ctypes.sizeof(wintypes.HMODULE)]:
            name = ctypes.create_unicode_buffer(32768)
            if psapi.GetModuleFileNameExW(handle,module,name,len(name)):
                result.append(Path(name.value))
        return result
    finally:
        kernel.CloseHandle(handle)


def visible_windows(pid):
    user = ctypes.WinDLL("user32",use_last_error=True)
    callback = ctypes.WINFUNCTYPE(wintypes.BOOL,wintypes.HWND,wintypes.LPARAM)
    user.GetWindowThreadProcessId.argtypes = (wintypes.HWND,ctypes.POINTER(wintypes.DWORD))
    user.IsWindowVisible.argtypes = (wintypes.HWND,)
    found = []
    def visit(hwnd, _):
        actual = wintypes.DWORD()
        user.GetWindowThreadProcessId(hwnd,ctypes.byref(actual))
        if actual.value==pid and user.IsWindowVisible(hwnd):
            found.append(hwnd)
        return True
    user.EnumWindows(callback(visit),0)
    return found


def default_gui(root, env, crt_names, qt_names):
    process = subprocess.Popen([str(root/"ImageCompress.exe")],env=env,cwd=root.parent,
                               stdin=subprocess.DEVNULL,stdout=subprocess.PIPE,stderr=subprocess.PIPE)
    windows = []
    try:
        deadline = time.monotonic()+15
        while process.poll() is None and time.monotonic()<deadline:
            windows = visible_windows(process.pid)
            if windows:
                break
            time.sleep(.05)
        if not windows:
            raise ValueError("Double-click/default launch did not create a visible window")
        modules = loaded_modules(process.pid)
        private = {p.name.lower():p for p in modules if p.name.lower().startswith("qt6") or p.name.lower() in crt_names|qt_names}
        if not {"qt6core.dll","qt6gui.dll","qt6qml.dll","qt6quick.dll","qwindows.dll",*crt_names} <= set(private):
            raise ValueError("Expected Qt/compiler modules were not loaded")
        for name,path in private.items():
            if not path.resolve().is_relative_to((root/"runtime").resolve()):
                raise ValueError("Portable runtime leaked to an external dependency: " + str(path))
        user = ctypes.WinDLL("user32",use_last_error=True)
        user.PostMessageW.argtypes=(wintypes.HWND,wintypes.UINT,wintypes.WPARAM,wintypes.LPARAM)
        for window in windows:
            user.PostMessageW(window,0x10,0,0)
        stdout,stderr = process.communicate(timeout=10)
        if process.returncode:
            raise ValueError("Default GUI did not shut down cleanly: " + stderr.decode("utf8","replace"))
        if not (root/"data").is_dir() or Path(env["WS_DATA_DIR"]).exists():
            raise ValueError("Default portable state directory escaped the extracted directory")
        return {name:path.relative_to(root).as_posix() for name,path in sorted(private.items())}
    finally:
        if process.poll() is None:
            process.kill()
            process.communicate(timeout=10)


def run(root, args, env, timeout=60):
    result = subprocess.run([str(root/"ImageCompress.exe"),*map(str,args)],env=env,cwd=root.parent,
                            stdin=subprocess.DEVNULL,capture_output=True,encoding="utf8",errors="replace",timeout=timeout)
    if result.returncode:
        raise ValueError(f"Portable command failed ({result.returncode}): {result.stdout} {result.stderr}")
    return json.loads(result.stdout)


def runtime_info(root, env):
    info = run(root,["--runtime-info"],env)
    if not info.get("portable") or Path(info["data_dir"]).resolve() != (root/"data").resolve():
        raise ValueError("Portable edition/data directory is incorrect: "+str(info))
    for path in info["qt_modules"].values():
        if not Path(path).resolve().is_relative_to((root/"runtime").resolve()):
            raise ValueError("Qt runtime-info points outside the portable folder")
    return info


def smoke(root, work, env):
    source = work/"source.png"
    fixture(source)
    original = source.read_bytes()
    smoke_svg(work, lambda args: run(root, args, env))
    for fmt in ("png","jpg","webp","avif","heic"):
        value = run(root,["--process",source,"--mode","smart","--format",fmt,"--output-dir",work],env)
        path = Path(value["output"])
        head = path.read_bytes()[:48]
        brands = {head[8:12],*(head[i:i+4] for i in range(16,min(len(head),int.from_bytes(head[:4],"big"))-3,4))}
        matches = {"png":head.startswith(b"\x89PNG\r\n\x1a\n"),"jpg":head.startswith(b"\xff\xd8\xff"),
                   "webp":head[:4]==b"RIFF" and head[8:12]==b"WEBP","avif":b"avif" in brands,
                   "heic":bool(brands&{b"heic",b"heix"})}
        if not matches[fmt] or path.resolve()==source.resolve() or path.stat().st_size!=value["after"]:
            raise ValueError("Incorrect standalone output: "+fmt)
    if source.read_bytes()!=original:
        raise ValueError("Original input was modified")
    value = run(root,["--self-test",work/"ui"],env)
    if value.get("self_test")!="passed" or (work/"ui/window.png").stat().st_size<256:
        raise ValueError("Actual portable QML queue or screenshot failed")
    font = json.loads((root/"tools/portable-font.lock.json").read_bytes())
    if value.get("ui_font_family") != font["family"]:
        raise ValueError("Portable UI fell back to a different font: " + str(value))


def verify(package):
    package = Path(package)
    with tempfile.TemporaryDirectory(prefix="image-portable-check-") as scratch:
        work = Path(scratch)
        with zipfile.ZipFile(package) as archive:
            names = archive.namelist()
            if len(names)!=len(set(names)) or archive.testzip():
                raise ValueError("Duplicate or corrupt ZIP entries")
            prefixes = {PurePosixPath(name).parts[0] for name in names}
            if len(prefixes)!=1:
                raise ValueError("Portable ZIP must contain one top-level application folder")
            for name in names:
                relative = PurePosixPath(name)
                if relative.is_absolute() or ".." in relative.parts or "\\" in name or ":" in name:
                    raise ValueError("Invalid portable archive path: "+name)
            root = work/next(iter(prefixes))
            archive.extractall(work)
        manifest = json.loads((root/"PACKAGE-CONTENTS.json").read_bytes())
        if manifest.get("edition")!="portable":
            raise ValueError("This is not a portable package")
        actual = {p.relative_to(root).as_posix() for p in root.rglob("*") if p.is_file()}
        if actual != set(manifest["files"])|{"PACKAGE-CONTENTS.json"}:
            raise ValueError("Incomplete portable inventory")
        for name,expected in manifest["files"].items():
            file = root/name
            if hashlib.sha256(file.read_bytes()).hexdigest()!=expected:
                raise ValueError("Portable file hash mismatch: "+name)
            if file.suffix.lower() in {".py",".pyc",".pyd",".pdb"} or file.name.lower().startswith(("python","pyside")):
                raise ValueError("Unexpected development dependency: "+name)
        if (root/"WinShunImageCompress.exe").exists() or (root/"plugin.json").exists():
            raise ValueError("Standalone package must not contain a plugin launcher/manifest")
        lock = json.loads((root/"tools/portable-deps.lock.json").read_bytes())
        font_lock = json.loads((root/"tools/portable-font.lock.json").read_bytes())
        for name, record in font_lock["files"].items():
            if hashlib.sha256((root/name).read_bytes()).hexdigest() != record["sha256"]:
                raise ValueError("Bundled font or legal notice differs from its lock: " + name)
        env = clean_environment(work)
        runtime_info(root,env)
        qt_names = {Path(name).name.lower() for name in lock["qt_files"] if name.endswith(".dll")}
        private_modules = default_gui(root,env,set(lock["crt_files"]),qt_names)
        first = work/"first-output";first.mkdir()
        smoke(root,first,env)
        relocated = work/"移动 测试目录"/root.name
        relocated.parent.mkdir()
        root.rename(relocated)
        runtime_info(relocated,env)
        second = work/"relocated-output";second.mkdir()
        smoke(relocated,second,env)
        font_file = relocated/"fonts/AlibabaPuHuiTi-3-55-Regular.ttf"
        disabled_font = font_file.with_suffix(".disabled")
        font_file.rename(disabled_font)
        try:
            failure = subprocess.run([str(relocated/"ImageCompress.exe"),"--self-test",str(work/"missing-font")],
                                     env=env,stdin=subprocess.DEVNULL,capture_output=True,timeout=10)
            if failure.returncode != 1 or "字体" not in failure.stdout.decode("utf8", "replace"):
                raise ValueError("Missing portable font must fail instead of borrowing a host font")
        finally:
            disabled_font.rename(font_file)
        missing = relocated/"runtime-disabled"
        (relocated/"runtime").rename(missing)
        try:
            poisoned = dict(env)
            poisoned["WS_QT_DIR"] = str(Path(os.environ["LOCALAPPDATA"])/"Programs/WinShun")
            poisoned["PATH"] = poisoned["WS_QT_DIR"]+os.pathsep+poisoned["PATH"]
            failure = subprocess.run([str(relocated/"ImageCompress.exe"),"--runtime-info"],env=poisoned,
                                     stdin=subprocess.DEVNULL,capture_output=True,timeout=10)
            if failure.returncode!=3:
                raise ValueError("Missing private Qt must fail even when host Qt is available")
        finally:
            missing.rename(relocated/"runtime")
    return {"portable_check":"passed","version":manifest["version"],"bytes":package.stat().st_size,
            "sha256":hashlib.sha256(package.read_bytes()).hexdigest(),"private_modules":private_modules,
            "default_gui_visible":True,"local_data":True,"five_formats":True,"real_qml":True,
            "ui_font_family":font_lock["family"],"bundled_font_verified":True,"missing_font_rejected":True,
            "relocated_unicode_path":True,"missing_runtime_rejected":True}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("package",type=Path)
    parser.add_argument("--report",type=Path)
    args = parser.parse_args()
    result = verify(args.package)
    if args.report:
        with args.report.open("x",encoding="utf8") as output:
            json.dump(result,output,ensure_ascii=False,indent=2)
    print(json.dumps(result,ensure_ascii=False))
