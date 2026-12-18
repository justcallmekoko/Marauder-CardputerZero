#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
"""Validate radio-service package payload and maintainer scripts without host mutation."""
from pathlib import Path
import argparse
import os
import re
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


def smoke_scripts(preinst, postinst, postrm):
    with tempfile.TemporaryDirectory() as raw:
        staged = Path(raw)
        assert run_script(preinst, "install", staged).returncode == 0
        environment = os.environ.copy()
        environment["DPKG_ROOT"] = str(staged)
        result = subprocess.run(["/bin/sh", str(preinst), "upgrade", "0.6.116-rev1"],
                                env=environment, text=True, capture_output=True)
        assert result.returncode != 0 and "Remove the old Marauder" in result.stderr
        result = subprocess.run(["/bin/sh", str(preinst), "upgrade", "0.6.117-rev1"],
                                env=environment, text=True, capture_output=True)
        assert result.returncode == 0, result.stderr
        run_script(postinst, "configure", staged)
        run_script(postrm, "remove", staged)


STORE_SCRIPT_PATTERN = re.compile(
    r"rm\s+(-[a-zA-Z]+\s+)*/(\s|$|bin|etc|usr|var|home|boot|lib)"
    r"|(curl|wget)[^|]*\|\s*(ba)?sh|mkfs|/etc/(passwd|shadow|sudoers)"
    r"|dd\s+[^|]*of=/dev")


def check_store_scripts(*scripts):
    # Mirrors the Store's dangerous-pattern gate in validate-package-pr.sh.
    for script in scripts:
        assert not STORE_SCRIPT_PATTERN.search(script.read_text()), script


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

        c5_helper = payload / "usr/lib/marauder/c5-wardriver-flash"
        assert c5_helper.is_file() and not c5_helper.is_symlink() and mode(c5_helper) == 0o755
        assert c5_helper.read_bytes() == (ROOT / "src/platform/helpers/c5-wardriver-flash").read_bytes()
        c5_target = payload / "usr/lib/marauder/esptool_4_11/esptool/targets/esp32c5.py"
        assert c5_target.is_file() and not c5_target.is_symlink()
        assert (payload / "usr/lib/marauder/esptool_4_11/LICENSE").is_file()
        assert "esptool (>= 4.7)" in (control / "control").read_text()

        for name in ("radio-client", "radio-service", "lan-activity-session"):
            candidate = payload / "usr/lib/marauder" / name
            assert candidate.is_file() and not candidate.is_symlink() and mode(candidate) == 0o755
            assert candidate.read_bytes() == (ROOT / "src/platform/helpers" / name).read_bytes()
        for name in ("marauder-radio.socket", "marauder-radio@.service"):
            candidate = payload / "usr/lib/systemd/system" / name
            assert candidate.is_file() and not candidate.is_symlink()
            assert candidate.read_bytes() == (ROOT / "packaging" / name).read_bytes()
        assert not list(payload.rglob("*.sudoers"))

        preinst, postinst, postrm = (control / name for name in ("preinst", "postinst", "postrm"))
        for script in (preinst, postinst, postrm):
            assert script.is_file() and not script.is_symlink() and mode(script) == 0o755
            assert script.read_bytes() == (ROOT / "packaging" / script.name).read_bytes()
            subprocess.run(["/bin/sh", "-n", str(script)], check=True)
        check_store_scripts(preinst, postinst, postrm)
        smoke_scripts(preinst, postinst, postrm)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--package", type=Path)
    args = parser.parse_args()

    if args.package:
        validate_package(args.package.resolve())
    else:
        preinst, postinst, postrm = (ROOT / "packaging" / name for name in ("preinst", "postinst", "postrm"))
        for script in (preinst, postinst, postrm):
            subprocess.run(["/bin/sh", "-n", str(script)], check=True)
        check_store_scripts(preinst, postinst, postrm)
        smoke_scripts(preinst, postinst, postrm)
    print("Package payload and staged maintainer-script contracts passed")


if __name__ == "__main__":
    main()
