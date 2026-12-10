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


@unittest.skipUnless(os.name == "posix" and shutil.which("bash") and shutil.which("jq"),
                     "requires Ubuntu-style Actions shell and jq")
class V161PreparationShellTests(unittest.TestCase):
    def run_shell(self, overrides=None):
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
                V161_SOURCE_SHA=SHA,
                V161_PREPARATION_APPROVAL=APPROVAL,
                MOCK_HEAD=SHA,
                MOCK_MAIN=SHA,
                MOCK_PROTECTION="true",
            )
            env.update(overrides or {})
            run = subprocess.run(
                ["bash", "-c", shell], cwd=ROOT, env=env,
                capture_output=True, text=True, check=False,
            )
            return run, out.read_text(encoding="utf-8") if out.exists() else ""

    def test_exact_owner_dispatch(self):
        run, output = self.run_shell()
        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
        self.assertEqual(output.splitlines(), [
            "tag=v1.6.1", "version=1.6.1", "package_version=1.6.1", "prerelease=false",
        ])

    def test_push_does_not_prepare(self):
        run, output = self.run_shell({"GITHUB_EVENT_NAME": "push"})
        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
        self.assertEqual(output, "")

    def test_dispatch_refuses_missing_approval_or_source_provenance(self):
        cases = (
            ("V161_PREPARATION_APPROVAL", ""),
            ("V161_SOURCE_SHA", OTHER),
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


if __name__ == "__main__":
    unittest.main()
