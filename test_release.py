"""Publishing tests exercise missing inputs and immutable remote assets without network writes."""
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch
import zipfile

from tools import publish_release as release


class ReleaseTests(unittest.TestCase):
    def setUp(self):
        temp=tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root=Path(temp.name)
        self.dist=self.root/"dist"
        self.dist.mkdir()
        (self.root/"plugin.json").write_text(json.dumps({
            "id":"lifei6671.image-compress","version":"3.1.2","name":"Image compressor","minWinShun":"0.23.0"
        }),encoding="utf-8")
        self.env=patch.dict(os.environ,GH_REPO="lifei6671/winshun-image-compress",
                            GITHUB_REF_TYPE="tag",GITHUB_REF_NAME="v3.1.2")
        self.env.start()
        self.addCleanup(self.env.stop)
        source_check=patch("tools.fetch_sources.verify_sources")
        source_check.start()
        self.addCleanup(source_check.stop)
        portable_check=patch("tools.publish_release.verify_portable_sources")
        portable_check.start()
        self.addCleanup(portable_check.stop)
        self.patcher=patch.object(release,"ROOT",self.root)
        self.patcher.start()
        self.addCleanup(self.patcher.stop)

    def inputs(self):
        for name in ("lifei6671.image-compress-3.1.2.wsplugin","ImageCompress-3.1.2-windows-x64-portable.zip","lifei6671.image-compress-3.1.2-source.zip"):
            (self.dist/name).write_bytes(b"test artifact")
        (self.dist/"SOURCE-COMMIT.txt").write_text("a"*40,encoding="utf-8")
        (self.dist/"sources").mkdir()
        (self.dist/"sources"/"dependency-source.tar.gz").write_bytes(b"corresponding sources")
        (self.dist/"portable-sources").mkdir()
        (self.dist/"portable-sources"/"qt-source.tar.xz").write_bytes(b"Qt sources")

    def test_no_remote_operation_with_incomplete_inputs(self):
        with patch.object(release.subprocess,"check_output",return_value=release.REGISTRY_COMMIT), \
                patch.object(release.subprocess,"run") as run:
            with self.assertRaisesRegex(SystemExit,"Missing"):
                release.publish(self.dist,self.root)
            run.assert_not_called()

    def test_different_existing_package_is_never_overwritten(self):
        self.inputs()
        name="lifei6671.image-compress-3.1.2.wsplugin"
        calls=[]
        def gh(args,**kwargs):
            calls.append(args)
            if args[1:3]==["release","view"]:
                return subprocess.CompletedProcess(args,0,json.dumps({
                    "assets":[{"name":name}],"isDraft":True,"isPrerelease":False}))
            if args[1:3]==["release","download"]:
                (Path(args[-1])/name).write_bytes(b"previous published bytes")
                return subprocess.CompletedProcess(args,0)
            self.fail("Unexpected mutation "+str(args))
        with patch.object(release.subprocess,"check_output",return_value=release.REGISTRY_COMMIT), \
                patch.object(release.subprocess,"run",side_effect=gh):
            with self.assertRaisesRegex(SystemExit,"increment version"):
                release.publish(self.dist,self.root)
        self.assertEqual([args[2] for args in calls],["view","download"])

    def test_prerelease_is_not_treated_as_formal_release(self):
        self.inputs()
        response=subprocess.CompletedProcess([],0,json.dumps({
            "assets":[],"isDraft":False,"isPrerelease":True}))
        with patch.object(release.subprocess,"check_output",return_value=release.REGISTRY_COMMIT), \
                patch.object(release.subprocess,"run",return_value=response) as run:
            with self.assertRaisesRegex(SystemExit,"formal"):
                release.publish(self.dist,self.root)
            self.assertEqual(run.call_count,1)


    def test_incomplete_upload_never_publishes_draft(self):
        self.inputs()
        calls=[]
        def gh(args,**kwargs):
            calls.append(args)
            command=args[2]
            if command=="view":
                return subprocess.CompletedProcess(args,1,"")
            if command=="create":
                self.assertIn("--draft",args)
                return subprocess.CompletedProcess(args,0)
            if command=="upload":
                raise subprocess.CalledProcessError(1,args)
            self.fail("Unexpected mutation "+str(args))
        with patch.object(release.subprocess,"check_output",return_value=release.REGISTRY_COMMIT), \
                patch.object(release.subprocess,"run",side_effect=gh):
            with self.assertRaises(subprocess.CalledProcessError):
                release.publish(self.dist,self.root)
        self.assertNotIn("edit",[args[2] for args in calls])

    def test_missing_source_archive_stops_before_remote_changes(self):
        self.inputs()
        with patch.object(release.subprocess,"check_output",return_value=release.REGISTRY_COMMIT), \
                patch("tools.fetch_sources.verify_sources",side_effect=ValueError("missing source archive")), \
                patch.object(release.subprocess,"run") as run:
            with self.assertRaisesRegex(ValueError,"missing source archive"):
                release.publish(self.dist,self.root)
            run.assert_not_called()

    def test_unknown_draft_attachment_is_not_published(self):
        self.inputs()
        response=subprocess.CompletedProcess([],0,json.dumps({
            "assets":[{"name":"internal-notes.pdf"}],"isDraft":True,"isPrerelease":False}))
        with patch.object(release.subprocess,"check_output",return_value=release.REGISTRY_COMMIT), \
                patch.object(release.subprocess,"run",return_value=response) as run:
            with self.assertRaisesRegex(SystemExit,"unexpected attachments"):
                release.publish(self.dist,self.root)
            self.assertEqual(run.call_count,1)

    def test_missing_portable_runtime_stops_before_remote_changes(self):
        self.inputs()
        (self.dist/"ImageCompress-3.1.2-windows-x64-portable.zip").unlink()
        with patch.object(release.subprocess,"check_output",return_value=release.REGISTRY_COMMIT), patch.object(release.subprocess,"run") as run:
            with self.assertRaisesRegex(SystemExit,"Missing"):
                release.publish(self.dist,self.root)
            run.assert_not_called()

    def test_missing_qt_sources_stops_before_remote_changes(self):
        self.inputs()
        with patch.object(release.subprocess,"check_output",return_value=release.REGISTRY_COMMIT), patch.object(release,"verify_portable_sources",side_effect=ValueError("missing Qt sources")), patch.object(release.subprocess,"run") as run:
            with self.assertRaisesRegex(ValueError,"missing Qt sources"):
                release.publish(self.dist,self.root)
            run.assert_not_called()

    def test_formal_release_contains_both_editions_and_qt_sources(self):
        self.inputs()
        uploaded=[]
        published=[]
        def gh(args,**kwargs):
            if args[1:3]==["release","view"]:
                return subprocess.CompletedProcess(args,1,"")
            if args[1:3]==["release","upload"]:
                uploaded.append(Path(args[-1]).name)
            if args[1:3]==["release","edit"]:
                published.append(args)
                self.assertIn("ImageCompress-3.1.2-windows-x64-portable.zip",uploaded)
                self.assertIn("lifei6671.image-compress-3.1.2.wsplugin",uploaded)
                self.assertIn("lifei6671.image-compress-3.1.2-third-party-sources.zip",uploaded)
            return subprocess.CompletedProcess(args,0,"")
        def output(args,**kwargs):
            return release.REGISTRY_COMMIT if args[0]=="git" else '{"id":"lifei6671.image-compress"}'
        for length in (40,64):
            with self.subTest(commit_length=length):
                (self.dist/"SOURCE-COMMIT.txt").write_text("a"*length,encoding="utf8")
                with patch.object(release.subprocess,"check_output",side_effect=output), patch.object(release.subprocess,"run",side_effect=gh), patch.dict(os.environ,{"GITHUB_STEP_SUMMARY":""}):
                    release.publish(self.dist,self.root)
        self.assertEqual(len(published),2)
        self.assertNotIn("dependency-source.tar.gz",uploaded)
        self.assertNotIn("qt-source.tar.xz",uploaded)
        self.assertIn("SHA256SUMS.txt",uploaded)
        self.assertEqual(set(uploaded),{"lifei6671.image-compress-3.1.2.wsplugin",
                         "ImageCompress-3.1.2-windows-x64-portable.zip",
                         "lifei6671.image-compress-3.1.2-source.zip","SOURCE-COMMIT.txt",
                         "lifei6671.image-compress-3.1.2-third-party-sources.zip","SHA256SUMS.txt"})
        sums=(self.dist/"SHA256SUMS.txt").read_text(encoding="utf8")
        self.assertEqual(len(sums.splitlines()),5)
        self.assertNotIn("dependency-source.tar.gz",sums)

    def test_source_bundle_preserves_archives_and_relative_checksums(self):
        self.inputs()
        # Identical basenames in the two source groups must remain distinct.
        (self.dist/"portable-sources"/"dependency-source.tar.gz").write_bytes(b"different Qt source")
        path=release.bundle_sources(self.dist,"third-party-sources.zip")
        with zipfile.ZipFile(path) as archive:
            expected={"sources/dependency-source.tar.gz":b"corresponding sources",
                      "portable-sources/dependency-source.tar.gz":b"different Qt source",
                      "portable-sources/qt-source.tar.xz":b"Qt sources"}
            self.assertEqual(set(archive.namelist()),set(expected)|{"SHA256SUMS.txt"})
            sums=archive.read("SHA256SUMS.txt").decode().splitlines()
            self.assertEqual(len(sums),len(expected))
            for name,data in expected.items():
                self.assertEqual(archive.read(name),data)
                self.assertIn(f"{release.hashlib.sha256(data).hexdigest()}  {name}",sums)

    def test_source_bundle_is_reproducible_and_never_replaces_different_bytes(self):
        self.inputs()
        path=release.bundle_sources(self.dist,"third-party-sources.zip")
        before=path.read_bytes()
        os.utime(self.dist/"sources"/"dependency-source.tar.gz",(1700000000,1700000000))
        self.assertEqual(release.bundle_sources(self.dist,path.name).read_bytes(),before)
        (self.dist/"sources"/"dependency-source.tar.gz").write_bytes(b"modified source")
        with self.assertRaisesRegex(FileExistsError,"differs"):
            release.bundle_sources(self.dist,path.name)
        self.assertEqual(path.read_bytes(),before)

    def test_empty_source_group_stops_before_remote_changes(self):
        self.inputs()
        (self.dist/"portable-sources"/"qt-source.tar.xz").unlink()
        with patch.object(release.subprocess,"check_output",return_value=release.REGISTRY_COMMIT), patch.object(release.subprocess,"run") as run:
            with self.assertRaisesRegex(SystemExit,"Missing corresponding"):
                release.publish(self.dist,self.root)
            run.assert_not_called()

    def test_malformed_commit_identity_never_reaches_remote_mutation(self):
        self.inputs()
        for identity in ("a"*39,"a"*41,"a"*63,"a"*65,"g"*64):
            with self.subTest(identity=identity):
                (self.dist/"SOURCE-COMMIT.txt").write_text(identity,encoding="utf8")
                with patch.object(release.subprocess,"check_output",return_value=release.REGISTRY_COMMIT), patch.object(release.subprocess,"run") as run:
                    with self.assertRaisesRegex(SystemExit,"Invalid source commit"):
                        release.publish(self.dist,self.root)
                    run.assert_not_called()
