"""Publishing tests exercise missing inputs and immutable remote assets without network writes."""
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

from tools import publish_release as release


class ReleaseTests(unittest.TestCase):
    def setUp(self):
        temp=tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root=Path(temp.name)
        self.dist=self.root/"dist"
        self.dist.mkdir()
        (self.root/"plugin.json").write_text(json.dumps({
            "id":"lifei.image-compress","version":"2.1.2","name":"Image compressor","minWinShun":"0.23.0"
        }),encoding="utf-8")
        self.env=patch.dict(os.environ,GH_REPO="lifei6671/winshun-image-compress",
                            GITHUB_REF_TYPE="tag",GITHUB_REF_NAME="v2.1.2")
        self.env.start()
        self.addCleanup(self.env.stop)
        source_check=patch("tools.fetch_sources.verify_sources")
        source_check.start()
        self.addCleanup(source_check.stop)
        self.patcher=patch.object(release,"ROOT",self.root)
        self.patcher.start()
        self.addCleanup(self.patcher.stop)

    def inputs(self):
        for name in ("lifei.image-compress-2.1.2.wsplugin","lifei.image-compress-2.1.2-source.zip"):
            (self.dist/name).write_bytes(b"test artifact")
        (self.dist/"SOURCE-COMMIT.txt").write_text("a"*40,encoding="utf-8")
        (self.dist/"sources").mkdir()
        (self.dist/"sources"/"dependency-source.tar.gz").write_bytes(b"corresponding sources")

    def test_no_remote_operation_with_incomplete_inputs(self):
        with patch.object(release.subprocess,"check_output",return_value=release.REGISTRY_COMMIT), \
                patch.object(release.subprocess,"run") as run:
            with self.assertRaisesRegex(SystemExit,"Missing"):
                release.publish(self.dist,self.root)
            run.assert_not_called()

    def test_different_existing_package_is_never_overwritten(self):
        self.inputs()
        name="lifei.image-compress-2.1.2.wsplugin"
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
