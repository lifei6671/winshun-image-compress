"""One killable encoder process per active UI task. Only the parent publishes."""
from dataclasses import asdict
import json
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import time


def windows_job(proc, memory):
    import ctypes as c
    from ctypes import wintypes as w
    class Basic(c.Structure):
        _fields_ = [("process_time", c.c_int64), ("job_time", c.c_int64), ("flags", w.DWORD),
                    ("min_ws", c.c_size_t), ("max_ws", c.c_size_t), ("max_processes", w.DWORD),
                    ("affinity", c.c_size_t), ("priority", w.DWORD), ("schedule", w.DWORD)]
    class Extended(c.Structure):
        _fields_ = [("basic", Basic), ("io", c.c_uint64 * 6), ("process_memory", c.c_size_t),
                    ("job_memory", c.c_size_t), ("peak_process", c.c_size_t), ("peak_job", c.c_size_t)]
    api = c.WinDLL("kernel32", use_last_error=True)
    api.CreateJobObjectW.argtypes = [c.c_void_p, w.LPCWSTR]
    api.CreateJobObjectW.restype = w.HANDLE
    api.SetInformationJobObject.argtypes = [w.HANDLE, c.c_int, c.c_void_p, w.DWORD]
    api.AssignProcessToJobObject.argtypes = [w.HANDLE, w.HANDLE]
    api.CloseHandle.argtypes = [w.HANDLE]
    handle = api.CreateJobObjectW(None,None)
    if not handle:
        raise c.WinError(c.get_last_error())
    limit = Extended()
    limit.basic.flags = 0x2000 | 0x200  # KILL_ON_JOB_CLOSE, JOB_MEMORY
    limit.job_memory = memory
    if not (api.SetInformationJobObject(handle, 9, c.byref(limit), c.sizeof(limit))
            and api.AssignProcessToJobObject(handle, w.HANDLE(int(proc._handle)))):
        error = c.WinError(c.get_last_error())
        api.CloseHandle(handle)
        raise error
    return lambda: api.CloseHandle(handle)


def run_job(source, options, cancel, seconds):
    from image_engine import ROOT, Result
    from image_safety import available_memory, check_cancel, publish, ImageError
    deadline = time.monotonic() + seconds
    with tempfile.TemporaryDirectory(prefix="winshun-encode-") as temp:
        stage = Path(temp)
        # The worker waits on stdin until it belongs to the job. No child codec can escape.
        threads = str(min(2, os.cpu_count() or 1))
        env = dict(os.environ, OMP_NUM_THREADS=threads, RAYON_NUM_THREADS=threads)
        with subprocess.Popen([sys.executable, "-B", str(ROOT/"image_tasks.py"), temp],
                stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                start_new_session=os.name != "nt", env=env,
                creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0)) as proc:
            close_job = None
            try:
                memory = min(1536 * 1024**2, available_memory() // 2)
                if os.name == "nt":
                    close_job = windows_job(proc, memory)
                msg = {"source":str(source.resolve()), "options":asdict(options),
                       "remaining":max(0,deadline-time.monotonic()), "memory":memory}
                proc.stdin.write(json.dumps(msg).encode("ascii"))
                proc.stdin.close()
                while proc.poll() is None and time.monotonic() < deadline:
                    if cancel.wait(.025):
                        check_cancel(cancel)
                late = proc.poll() is None
            finally:
                if close_job:
                    close_job()
                elif proc.poll() is None:
                    if os.name == "nt":
                        proc.kill()
                    else:
                        os.killpg(proc.pid, signal.SIGKILL)
                proc.wait()
        check_cancel(cancel)
        if (stage/"error.json").exists():
            raise ImageError(json.loads((stage/"error.json").read_text(encoding="utf-8")))
        if not late and proc.returncode:
            raise ImageError(f"编码进程异常退出（{proc.returncode}）")
        states = sorted(stage.glob("winner-*.json"))
        if not states:
            raise ImageError("已到处理时限，尚无可验证的结果" if late else "编码进程未返回可验证的结果")
        entry = json.loads(states[-1].read_text(encoding="utf-8"))
        if late:
            entry["note"] += "，达到时限，使用已验证结果"
        out = publish(source, Path(options.output_dir).expanduser() if options.output_dir else source.parent,
                      entry["suffix"], entry["same"], stage/entry["file"], cancel)
        return Result(str(source), str(out), entry["before"], entry["after"], entry["note"], entry["metrics"])


def atom_json(path, value):
    temp = path.with_suffix(".tmp")
    temp.write_text(json.dumps(value, ensure_ascii=False), encoding="utf-8")
    # Fresh names avoid replacing an existing JSON file held by an indexer.
    # Retry only a short-lived Windows sharing denial on this private file.
    for retry in range(5):
        try:
            temp.rename(path)
            return
        except PermissionError as exc:
            if getattr(exc,"winerror",None) not in (5,32,33) or retry == 4:
                raise
            time.sleep(.015*(retry+1))


def worker(stage):
    import threading
    from image_engine import compress, Options
    tempfile.tempdir = str(stage)
    msg = json.load(sys.stdin)
    if os.name != "nt":
        import resource
        if hasattr(resource, "RLIMIT_AS"):
            resource.setrlimit(resource.RLIMIT_AS, (msg["memory"], msg["memory"]))
    current = {}
    generation = 0
    def commit():
        nonlocal generation
        atom_json(stage/f"winner-{generation:03}.json", current)
        generation += 1
    def record(data, info):
        # Two private slots keep the previous result valid across interruption.
        slot = "b" if current.get("file") == "a" else "a"
        (stage/slot).write_bytes(data)
        current.update(info, file=slot)
        commit()
    deadline = time.monotonic() + max(0, msg["remaining"]-.10)
    try:
        note, metrics = compress(Path(msg["source"]), Options(**msg["options"]), threading.Event(), record, deadline)
        current.update(note=note, metrics=metrics)
        commit()
    except Exception as exc:
        atom_json(stage/"error.json", str(exc) or type(exc).__name__)


if __name__ == "__main__":
    worker(Path(sys.argv[1]))
