#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
"""Validate raw-HCI package payload and maintainer scripts without host mutation."""
from pathlib import Path
import argparse
import os
import shutil
import stat
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def mode(path):
    return stat.S_IMODE(path.stat().st_mode)


def run_script(script, action, staged, check=True):
    environment = os.environ.copy()
    environment["DPKG_ROOT"] = str(staged)
    return subprocess.run(
        ["/bin/sh", str(script), action], env=environment, text=True,
        capture_output=True, check=check)


def smoke_scripts(postinst, postrm, sudoers):
    with tempfile.TemporaryDirectory() as raw:
        staged = Path(raw)
        packaged_rule = staged / "usr/share/marauder_cardputerzero/marauder-monitor.sudoers"
        packaged_rule.parent.mkdir(parents=True)
        shutil.copyfile(sudoers, packaged_rule)
        (staged / "etc/sudoers.d").mkdir(parents=True)

        run_script(postinst, "configure", staged)
        lock_dir = staged / "run/lock/marauder-bluetooth"
        installed_rule = staged / "etc/sudoers.d/marauder-monitor"
        assert lock_dir.is_dir() and mode(lock_dir) == 0o755
        assert installed_rule.read_text() == sudoers.read_text()
        assert mode(installed_rule) == 0o440
        subprocess.run(["/usr/sbin/visudo", "-cf", str(installed_rule)], check=True,
                       stdout=subprocess.DEVNULL)

        run_script(postrm, "remove", staged)
        assert not installed_rule.exists()
        assert not lock_dir.exists()

        installed_rule.write_text("unrelated local policy\n")
        result = run_script(postinst, "configure", staged, check=False)
        assert result.returncode != 0
        assert installed_rule.read_text() == "unrelated local policy\n"
        run_script(postrm, "purge", staged)
        assert installed_rule.read_text() == "unrelated local policy\n"


def validate_package(package):
    with tempfile.TemporaryDirectory() as raw:
        root = Path(raw)
        payload, control = root / "payload", root / "control"
        subprocess.run(["dpkg-deb", "-x", str(package), str(payload)], check=True)
        subprocess.run(["dpkg-deb", "-e", str(package), str(control)], check=True)

        helper = payload / "usr/lib/marauder/raw-hci-advertise-session"
        matches = list(payload.rglob("raw-hci-advertise-session"))
        assert matches == [helper], matches
        assert helper.is_file() and not helper.is_symlink() and mode(helper) == 0o755
        assert helper.read_bytes() == (
            ROOT / "src/platform/helpers/raw-hci-advertise-session").read_bytes()

        sudoers = payload / "usr/share/marauder_cardputerzero/marauder-monitor.sudoers"
        assert sudoers.is_file() and not sudoers.is_symlink() and mode(sudoers) == 0o644
        assert sudoers.read_bytes() == (ROOT / "packaging/marauder-monitor.sudoers").read_bytes()
        subprocess.run(["/usr/sbin/visudo", "-cf", str(sudoers)], check=True,
                       stdout=subprocess.DEVNULL)

        postinst, postrm = control / "postinst", control / "postrm"
        for script in (postinst, postrm):
            assert script.is_file() and not script.is_symlink() and mode(script) == 0o755
            assert script.read_bytes() == (ROOT / "packaging" / script.name).read_bytes()
            subprocess.run(["/bin/sh", "-n", str(script)], check=True)
        smoke_scripts(postinst, postrm, sudoers)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--package", type=Path)
    args = parser.parse_args()

    if args.package:
        validate_package(args.package.resolve())
    else:
        postinst, postrm = ROOT / "packaging/postinst", ROOT / "packaging/postrm"
        for script in (postinst, postrm):
            subprocess.run(["/bin/sh", "-n", str(script)], check=True)
        smoke_scripts(postinst, postrm, ROOT / "packaging/marauder-monitor.sudoers")
    print("Package payload and staged maintainer-script contracts passed")


if __name__ == "__main__":
    main()
