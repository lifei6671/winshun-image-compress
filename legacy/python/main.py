"""WinShun JSON-RPC bridge. Desktop actions share the standalone drop window."""
import sys
sys.dont_write_bytecode = True
import winshun
import launcher

try:
    import image_engine as engine
    LOAD_ERROR = ""
except (ImportError, OSError) as exc:
    LOAD_ERROR = str(exc)


def query(request, plugin):
    if LOAD_ERROR:
        return [winshun.item("dependency-error", "图片引擎未就绪", LOAD_ERROR, valid=False)]
    return [winshun.item("open", "图片压缩与格式转换", "拖入图片自动压缩，保留原图",
        favorite=not request.text, data={"paths": engine.parse_paths(request.text)},
        actions=[winshun.action("open", "打开工具")])]


def open_tool(plugin, paths=()):
    if LOAD_ERROR:
        plugin.notify_user("图片引擎未就绪：" + LOAD_ERROR)
        return
    try:
        launcher.launch(paths, directory=plugin.data_dir or launcher.data_dir(),
                        appearance={"theme": getattr(plugin, "theme", "dark")})
    except OSError as exc:
        plugin.notify_user("无法打开图片工具：" + str(exc))


def action(request, plugin):
    paths = request.files if request.trigger == "files" else request.item.get("data", {}).get("paths", [])
    if not paths and request.text and not LOAD_ERROR:
        paths = engine.parse_paths(request.text)
    open_tool(plugin, paths)
    return [winshun.hide()]


def appearance_changed(appearance, plugin):
    launcher.update_appearance(plugin.data_dir or launcher.data_dir(),
                               {"theme": appearance.get("theme", "dark")})


if __name__ == "__main__":
    winshun.serve(query, on_action=action, on_show_settings=open_tool,
                  on_appearance=appearance_changed, name="lifei.image-compress")
