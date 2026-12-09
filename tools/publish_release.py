"""Publish checked tag artifacts without replacing existing Release attachments."""
import argparse
import hashlib
import json
import os
import re
import runpy
import shutil
from pathlib import Path
import subprocess
import tempfile
import zipfile

REGISTRY_COMMIT = "d6d9d44d6bb0dbf3f510930a2b8b8f731529d325"

ROOT = Path(__file__).resolve().parents[1]


def sha(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream,"sha256").hexdigest()


def verify_portable_sources(directory):
    api = runpy.run_path(str(Path(__file__).with_name("portable-sources.py")))
    api["verify_sources"](directory)


def bundle_sources(directory, name):
    """Keep verified upstream archives intact in one reproducible, streamed ZIP."""
    files = []
    for folder in ("sources", "portable-sources"):
        contents = sorted((directory / folder).iterdir())
        if not contents or any(not path.is_file() for path in contents):
            raise SystemExit("Missing corresponding dependency sources")
        files.extend(contents)
    target = directory / name
    checksums = "".join(f"{sha(path)}  {path.relative_to(directory).as_posix()}\n" for path in files)

    def info(name):
        item = zipfile.ZipInfo(name, (2026, 1, 1, 0, 0, 0))
        item.create_system = 0
        item.external_attr = 0o100644 << 16
        return item

    with tempfile.TemporaryDirectory(dir=directory) as temp:
        pending = Path(temp) / name
        # Source tarballs are already compressed; storing avoids wasted CPU.
        with zipfile.ZipFile(pending, "w", compression=zipfile.ZIP_STORED) as archive:
            for path in files:
                item = info(path.relative_to(directory).as_posix())
                item.file_size = path.stat().st_size
                with path.open("rb") as source, archive.open(item, "w") as output:
                    shutil.copyfileobj(source, output, 1024 * 1024)
            archive.writestr(info("SHA256SUMS.txt"), checksums.encode("utf-8"))
        if target.exists():
            if sha(target) != sha(pending):
                raise FileExistsError("Corresponding source bundle differs: " + str(target))
        elif os.name == "nt":
            pending.rename(target)
        else:
            os.link(pending, target)
    return target


def publish(directory, registry):
    manifest=json.loads((ROOT/"plugin.json").read_text(encoding="utf-8"))
    version=manifest["version"]
    tag="v"+version
    if os.environ.get("GITHUB_REF_TYPE")!="tag" or os.environ.get("GITHUB_REF_NAME")!=tag:
        raise SystemExit("Publish only from tag "+tag)
    repo=os.environ.get("GH_REPO")
    if repo!="lifei6671/winshun-image-compress":
        raise SystemExit("Unexpected repository")
    revision=subprocess.check_output(["git","-C",str(registry),"rev-parse","HEAD"],text=True).strip()
    if revision!=REGISTRY_COMMIT:
        raise SystemExit("Official tool revision mismatch")
    package=directory/f"{manifest['id']}-{version}.wsplugin"
    source=directory/f"{manifest['id']}-{version}-source.zip"
    portable=directory/f"ImageCompress-{version}-windows-x64-portable.zip"
    required=(package,portable,source,directory/"SOURCE-COMMIT.txt")
    if not all(p.is_file() for p in required):
        raise SystemExit("Missing plugin/portable package, source archive or commit identity")
    if __package__:
        from .fetch_sources import verify_sources
    else:
        from fetch_sources import verify_sources
    verify_sources(directory/"sources")
    verify_portable_sources(directory/"portable-sources")
    source_bundle=bundle_sources(directory,f"{manifest['id']}-{version}-third-party-sources.zip")
    attachments=[*required,source_bundle]
    names=[p.name for p in attachments]+["SHA256SUMS.txt"]
    if len(names)!=len(set(names)):
        raise SystemExit("Duplicate release attachment name")
    sums=directory/"SHA256SUMS.txt"
    sums.write_text("".join(f"{sha(p)}  {p.name}\n" for p in attachments),encoding="utf-8")
    attachments.append(sums)
    notes=directory/"release-notes.md"
    commit=(directory/"SOURCE-COMMIT.txt").read_text(encoding="utf-8-sig").strip()
    if not re.fullmatch(r"(?:[0-9a-f]{40}|[0-9a-f]{64})",commit):
        raise SystemExit("Invalid source commit")
    notes.write_text(f"""本地智能图片压缩与格式转换，支持拖放与右键操作。版本 {version} 的构建及对应源码见本 Release 附件。Windows x64 的独立绿色版解压后运行 ImageCompress.exe，无需 Win顺或 Python；插件版需要提供 Qt 6.12 的 Win顺 {manifest['minWinShun']} 或更高版本。HEIC 的复杂图层/HDR 会按能力保留原文件或拒绝转换。

源码提交为 {commit}。对应源码和第三方源归档附在本 Release 中。构建与限制见仓库 README、RELEASE.md 和 THIRD-PARTY.md。本包按未审核原生插件收录。

Local image compression and conversion with bounded quality checks. The standalone Windows x64 portable ZIP includes its Qt runtime and needs no WinShun or Python installation. The plugin edition uses Qt 6.12 supplied by WinShun {manifest['minWinShun']} or newer. Complex HEIC/HDR sources are preserved or rejected when complete conversion cannot be verified.
""",encoding="utf-8")
    present=subprocess.run(["gh","release","view",tag,"--json","assets,isDraft,isPrerelease"],capture_output=True,text=True)
    if present.returncode:
        subprocess.run(["gh","release","create",tag,"--verify-tag","--title",manifest["name"]+" "+version,
                        "--notes-file",str(notes),"--draft"],check=True)
        existing=set()
        draft=True
    else:
        state=json.loads(present.stdout)
        if state["isPrerelease"]:
            raise SystemExit("Plugin registry requires a formal Release")
        draft=state["isDraft"]
        existing={a["name"] for a in state["assets"]}
    if draft and existing - set(names):
        raise SystemExit("Draft contains unexpected attachments")
    if not draft and any(path.name not in existing for path in attachments):
        raise SystemExit("Existing formal Release has incomplete attachments")
    # Compare every pre-existing attachment before uploading any new file.
    with tempfile.TemporaryDirectory(prefix="winshun-release-compare-") as temp:
        for path in attachments:
            if path.name in existing:
                subprocess.run(["gh","release","download",tag,"--pattern",path.name,"--dir",temp],check=True)
                if sha(Path(temp)/path.name)!=sha(path):
                    raise SystemExit("Published attachment differs, increment version: "+path.name)
    for path in attachments:
        if path.name not in existing:
            subprocess.run(["gh","release","upload",tag,str(path)],check=True)
    if draft:
        subprocess.run(["gh","release","edit",tag,"--draft=false"],check=True)
    url=f"https://github.com/{repo}/releases/download/{tag}/{package.name}"
    entry=subprocess.check_output(["python3",str(registry/"tools/entry.py"),url,"--category","images","--print"],text=True)
    out=directory/"plugins"/(manifest["id"]+".json")
    out.parent.mkdir(exist_ok=True)
    out.write_text(entry,encoding="utf-8")
    summary=os.environ.get("GITHUB_STEP_SUMMARY")
    if summary:
        with open(summary,"a",encoding="utf-8") as stream:
            stream.write("## 插件库条目\n\n保存为 `plugins/"+out.name+"` 并向 LingCore/WinShun-plugins 提交 PR。\n\n```json\n"+entry+"\n```\n")


if __name__=="__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory",type=Path)
    parser.add_argument("--registry",type=Path,required=True)
    args=parser.parse_args()
    publish(args.directory.resolve(),args.registry.resolve())
