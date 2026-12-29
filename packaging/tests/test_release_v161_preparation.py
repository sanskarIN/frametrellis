# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the offline v1.6.1 gate and the actual Actions shell check."""
import os
import shlex
import shutil
import subprocess
import sys
import tempfile
import textwrap
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
VERSION_TOOL = ROOT / "packaging" / "release_version.py"
PREPARE = ROOT / ".github" / "workflows" / "release.yml"
LEGACY = ROOT / ".github" / "workflows" / "release-assets.yml"
APPROVAL = "PREPARE-v1.6.1-WINDOWS-X64-SOURCE-BUILDS"
APPROVAL_162 = "PREPARE-v1.6.2-WINDOWS-X64-SOURCE-BUILDS"
APPROVAL_163 = "PREPARE-v1.6.3-WINDOWS-X64-SOURCE-BUILDS"
SHA = "a" * 40
OTHER = "b" * 40


def version_cli(tag="v1.6.1", project="1.6.1", flags=()):
    return subprocess.run(
        [sys.executable, str(VERSION_TOOL), "--tag", tag, "--project-version", project, *flags],
        capture_output=True,
        text=True,
        check=False,
    )


class V161PreparationTests(unittest.TestCase):
    def test_exact_opt_in_requires_approval(self):
        flag = "--v161-source-build-assets"
        phrase = "--v161-preparation-approval"
        success = version_cli(flags=(flag, phrase, APPROVAL))
        success.check_returncode()
        self.assertIn("tag=v1.6.1", success.stdout.splitlines())
        self.assertIn("prerelease=false", success.stdout.splitlines())
        for args in ((flag,), (flag, phrase, "wrong"), (flag, phrase, APPROVAL + " "), (phrase,
                     APPROVAL), ("--windows-only-assets",), ("--v160-source-build-assets",)):
            with self.subTest(args=args):
                self.assertNotEqual(version_cli(flags=args).returncode, 0)

    def test_exact_v161_stable_only(self):
        for tag, project in (("v1.6.1-rc.1", "1.6.1"), ("v1.6.2", "1.6.2"),
                             ("v1.6.0", "1.6.0"), ("v1.6.1", "1.6.0")):
            with self.subTest(tag=tag, project=project):
                result = version_cli(
                    tag, project, ("--v161-source-build-assets", "--v161-preparation-approval",
                                   APPROVAL),
                )
                self.assertNotEqual(result.returncode, 0)
        version_cli("v1.6.0", "1.6.0", ("--v160-source-build-assets",)).check_returncode()

    def test_preparation_does_not_authorize_publication(self):
        prepare = PREPARE.read_text(encoding="utf-8")
        legacy = LEGACY.read_text(encoding="utf-8")
        self.assertNotIn("contents: write", prepare)
        self.assertNotIn("gh release ", prepare)
        self.assertNotIn("git push", prepare)
        self.assertIn("tag_name != 'v1.6.1'", legacy)
        self.assertIn("env.RELEASE_VERSION == '1.6.1'", prepare)
        self.assertIn("needs.check.outputs.version != ''", prepare)
        self.assertIn("SOURCE_COMMIT.txt", prepare)
        notes = (ROOT / "docs/releases/v1.6.1.md").read_text(encoding="utf-8")
        self.assertNotIn("OWNER-APPROVED", notes)
        self.assertNotIn(APPROVAL, notes)


class V162PreparationTests(unittest.TestCase):
    def test_scope_requires_exact_stable_version_and_approval(self):
        flag = "--v162-source-build-assets"
        phrase = "--v162-preparation-approval"
        good = (flag, phrase, APPROVAL_162)
        run = version_cli("v1.6.2", "1.6.2", good)
        run.check_returncode()
        self.assertIn("prerelease=false", run.stdout.splitlines())
        self.assertIn("tag=v1.6.2", run.stdout.splitlines())
        for tag, project, flags in (
            ("v1.6.2", "1.6.2", (flag,)),
            ("v1.6.2", "1.6.2", (flag, phrase, APPROVAL)),
            ("v1.6.2", "1.6.2", (flag, phrase, APPROVAL_162 + " ")),
            ("v1.6.2", "1.6.2", (phrase, APPROVAL_162)),
            ("v1.6.2", "1.6.2", ("--windows-only-assets",)),
            ("v1.6.2-rc.1", "1.6.2", good),
            ("v1.6.1", "1.6.1", good),
            ("v1.6.2", "1.6.1", good),
        ):
            with self.subTest(tag=tag, project=project, flags=flags):
                run = version_cli(tag, project, flags)
                self.assertNotEqual(run.returncode, 0)
                self.assertEqual(run.stdout, "")

    def test_offline_preparation_cannot_auto_attach(self):
        prepare = PREPARE.read_text(encoding="utf-8")
        self.assertNotIn("contents: write", prepare)
        self.assertNotIn("gh release ", prepare)
        self.assertNotIn("git push", prepare)
        self.assertIn("env.RELEASE_VERSION == '1.6.2'", prepare)
        self.assertIn("tag_name != 'v1.6.2'", LEGACY.read_text(encoding="utf-8"))
        notes = (ROOT / "docs/releases/v1.6.2.md").read_text(encoding="utf-8")
        self.assertNotIn("OWNER-APPROVED", notes)
        self.assertNotIn(APPROVAL_162, notes)


class V163PreparationTests(unittest.TestCase):
    def test_scope_requires_exact_stable_version_and_approval(self):
        flag = "--v163-source-build-assets"
        phrase = "--v163-preparation-approval"
        good = (flag, phrase, APPROVAL_163)
        run = version_cli("v1.6.3", "1.6.3", good)
        run.check_returncode()
        self.assertIn("prerelease=false", run.stdout.splitlines())
        self.assertIn("tag=v1.6.3", run.stdout.splitlines())
        for tag, project, flags in (
            ("v1.6.3", "1.6.3", (flag,)),
            ("v1.6.3", "1.6.3", (flag, phrase, APPROVAL_162)),
            ("v1.6.3", "1.6.3", (flag, phrase, APPROVAL_163 + " ")),
            ("v1.6.3", "1.6.3", (phrase, APPROVAL_163)),
            ("v1.6.3", "1.6.3", ("--windows-only-assets",)),
            ("v1.6.3-rc.1", "1.6.3", good),
            ("v1.6.1", "1.6.1", good),
            ("v1.6.3", "1.6.1", good),
        ):
            with self.subTest(tag=tag, project=project, flags=flags):
                run = version_cli(tag, project, flags)
                self.assertNotEqual(run.returncode, 0)
                self.assertEqual(run.stdout, "")

    def test_offline_preparation_cannot_auto_attach(self):
        prepare = PREPARE.read_text(encoding="utf-8")
        self.assertNotIn("contents: write", prepare)
        self.assertNotIn("gh release ", prepare)
        self.assertNotIn("git push", prepare)
        self.assertIn("env.RELEASE_VERSION == '1.6.3'", prepare)
        self.assertIn("tag_name != 'v1.6.3'", LEGACY.read_text(encoding="utf-8"))
        notes = (ROOT / "docs/releases/v1.6.3.md").read_text(encoding="utf-8")
        self.assertNotIn("OWNER-APPROVED", notes)
        self.assertNotIn(APPROVAL_163, notes)


@unittest.skipUnless(os.name == "posix" and shutil.which("bash") and shutil.which("jq"),
                     "requires Ubuntu-style Actions shell and jq")
class V161PreparationShellTests(unittest.TestCase):
    version = "1.6.1"
    source_input = "V161_SOURCE_SHA"
    approval_input = "V161_PREPARATION_APPROVAL"
    approval = APPROVAL

    def run_shell(self, overrides=None, notes=None):
        workflow = PREPARE.read_text(encoding="utf-8")
        start = workflow.index("        run: |", workflow.index("      - id: version"))
        end = workflow.index("\n  packages:", start)
        shell = textwrap.dedent(workflow[start:end].split("\n", 1)[1])
        with tempfile.TemporaryDirectory() as temp:
            scratch = Path(temp)
            bin_dir = scratch / "bin"
            bin_dir.mkdir()
            commands = {
                "git": '[[ "$*" == "rev-parse HEAD" ]] || exit 1\nprintf "%s\\n" "$MOCK_HEAD"',
                "gh": '[[ "$*" == "api repos/sanskarIN/frametrellis/branches/main" ]] || exit 1\n'
                      'printf \'{"protected": %s, "commit": {"sha": "%s"}}\\n\' '
                      '"$MOCK_PROTECTION" "$MOCK_MAIN"',
                "python3": f"exec {shlex.quote(sys.executable)} \"$@\"",
            }
            for name, command in commands.items():
                path = bin_dir / name
                path.write_text("#!/usr/bin/env bash\nset -euo pipefail\n" + command + "\n",
                                encoding="utf-8")
                path.chmod(0o700)
            # Isolate each historical version from the current CMake declaration.
            (scratch / "CMakeLists.txt").write_text(
                f"project(FrameTrellis VERSION {self.version})\n", encoding="utf-8",
            )
            (scratch / "packaging").mkdir()
            shutil.copyfile(VERSION_TOOL, scratch / "packaging/release_version.py")
            if notes != "missing":
                name = f"docs/releases/v{self.version}.md"
                release_notes = scratch / name
                release_notes.parent.mkdir(parents=True)
                if notes is None:
                    shutil.copyfile(ROOT / name, release_notes)
                else:
                    release_notes.write_text(notes, encoding="utf-8")
            out = scratch / "output"
            env = os.environ.copy()
            env.update(
                PATH=f"{bin_dir}:{env['PATH']}",
                GITHUB_OUTPUT=str(out),
                GITHUB_EVENT_NAME="workflow_dispatch",
                GITHUB_REPOSITORY="sanskarIN/frametrellis",
                GITHUB_REF="refs/heads/main",
                GITHUB_ACTOR="sanskarIN",
                GITHUB_TRIGGERING_ACTOR="sanskarIN",
                GITHUB_SHA=SHA,
                V161_SOURCE_SHA="",
                V161_PREPARATION_APPROVAL="",
                V162_SOURCE_SHA="",
                V162_PREPARATION_APPROVAL="",
                V163_SOURCE_SHA="",
                V163_PREPARATION_APPROVAL="",
                MOCK_HEAD=SHA,
                MOCK_MAIN=SHA,
                MOCK_PROTECTION="true",
            )
            env.update({self.source_input: SHA, self.approval_input: self.approval})
            env.update(overrides or {})
            run = subprocess.run(
                ["bash", "-c", shell], cwd=scratch, env=env,
                capture_output=True, text=True, check=False,
            )
            return run, out.read_text(encoding="utf-8") if out.exists() else ""

    def test_exact_owner_dispatch(self):
        run, output = self.run_shell()
        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
        self.assertEqual(output.splitlines(), [
            f"tag=v{self.version}", f"version={self.version}",
            f"package_version={self.version}", "prerelease=false",
        ])

    def test_push_does_not_prepare(self):
        run, output = self.run_shell({"GITHUB_EVENT_NAME": "push"})
        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
        self.assertEqual(output, "")

    def test_dispatch_refuses_missing_approval_or_source_provenance(self):
        cases = (
            (self.approval_input, ""),
            (self.source_input, OTHER),
            (self.source_input, "not-a-sha"),
            ("GITHUB_SHA", OTHER),
            ("MOCK_HEAD", OTHER),
            ("MOCK_MAIN", OTHER),
            ("MOCK_PROTECTION", "false"),
            ("GITHUB_ACTOR", "someone-else"),
            ("GITHUB_TRIGGERING_ACTOR", "someone-else"),
            ("GITHUB_REF", "refs/heads/another-branch"),
            ("GITHUB_REPOSITORY", "fork/frametrellis"),
            ("GITHUB_EVENT_NAME", "release"),
        )
        for key, value in cases:
            with self.subTest(key=key):
                run, output = self.run_shell({key: value})
                self.assertNotEqual(run.returncode, 0, run.stdout + run.stderr)
                self.assertEqual(output, "")


class V162PreparationShellTests(V161PreparationShellTests):
    version = "1.6.2"
    source_input = "V162_SOURCE_SHA"
    approval_input = "V162_PREPARATION_APPROVAL"
    approval = APPROVAL_162

    def test_historical_approval_cannot_authorize_this_version(self):
        run, output = self.run_shell({
            self.source_input: "",
            self.approval_input: "",
            "V161_SOURCE_SHA": SHA,
            "V161_PREPARATION_APPROVAL": APPROVAL,
        })
        self.assertNotEqual(run.returncode, 0)
        self.assertEqual(output, "")

    def test_unusable_notes_never_emit_candidate_outputs(self):
        for notes in ("missing", "# FrameTrellis 1.6.2 draft\n"):
            with self.subTest(notes=notes):
                run, output = self.run_shell(notes=notes)
                self.assertNotEqual(run.returncode, 0)
                self.assertEqual(output, "")


class V163PreparationShellTests(V162PreparationShellTests):
    version = "1.6.3"
    source_input = "V163_SOURCE_SHA"
    approval_input = "V163_PREPARATION_APPROVAL"
    approval = APPROVAL_163

    def run_shell(self, overrides=None, notes=None):
        if notes is None:
            notes = "# FrameTrellis 1.6.3\n\nReviewed notes for test fixture.\n"
        return super().run_shell(overrides, notes)

    def test_current_draft_notes_block_candidate(self):
        notes = (ROOT / "docs/releases/v1.6.3.md").read_text(encoding="utf-8")
        run, output = self.run_shell(notes=notes)
        self.assertIn("DRAFT", notes)
        self.assertNotEqual(run.returncode, 0)
        self.assertIn("DRAFT / NOT RELEASED", run.stderr + run.stdout)
        self.assertEqual(output, "")

    def test_v162_inputs_do_not_authorize_v163(self):
        run, output = self.run_shell({
            self.source_input: "", self.approval_input: "",
            "V162_SOURCE_SHA": SHA, "V162_PREPARATION_APPROVAL": APPROVAL_162,
        })
        self.assertNotEqual(run.returncode, 0)
        self.assertEqual(output, "")


if __name__ == "__main__":
    unittest.main()
