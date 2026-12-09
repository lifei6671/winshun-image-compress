"""Atomic, exclusive publication of a completed image."""
from pathlib import Path
import os
import shutil
import tempfile


class ImageError(ValueError):
    pass


class Cancelled(Exception):
    pass


def check_cancel(cancel):
    if cancel.is_set():
        raise Cancelled()


def publish(source, destination, suffix, same_format, payload, cancel):
    """Both rename on Windows and link on POSIX atomically refuse a taken name."""
    destination.mkdir(parents=True, exist_ok=True)
    stem = source.stem + ("-compressed" if same_format else "-converted")
    temporary = None
    try:
        with tempfile.NamedTemporaryFile(prefix=".image-compress-", dir=destination, delete=False) as stream:
            temporary = Path(stream.name)
            if isinstance(payload, Path):
                with payload.open("rb") as reader:
                    shutil.copyfileobj(reader, stream, 1024 * 1024)
            else:
                stream.write(payload)
        for number in range(10000):
            check_cancel(cancel)
            path = destination / (stem + (f"-{number}" if number else "") + suffix)
            try:
                if os.name == "nt":
                    os.rename(temporary, path)
                else:
                    os.link(temporary, path)
                return path
            except FileExistsError:
                continue
        raise ImageError("输出文件重名过多，请更换输出目录")
    finally:
        if temporary is not None:
            temporary.unlink(missing_ok=True)
