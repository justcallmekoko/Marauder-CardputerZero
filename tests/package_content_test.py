#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
"""Validate radio-service package payload and maintainer scripts without host mutation."""
from pathlib import Path
import argparse
import os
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
        assert result.returncode == 0, result.stderr

        target = staged / "etc/sudoers.d/marauder-monitor"
        target.parent.mkdir(parents=True)
        lines = ["# Managed by the marauder package; removed on package removal.",
                 "%sudo ALL=(root) NOPASSWD: /usr/lib/marauder/monitor-session",
                 "%sudo ALL=(root) NOPASSWD: /usr/lib/marauder/ble-hci-monitor",
                 "%sudo ALL=(root) NOPASSWD: /usr/lib/marauder/app-updater install",
                 '%sudo ALL=(root) NOPASSWD: /usr/lib/marauder/evil-portal-session ""']
        for count in range(2, 6):
            # All historical managed rules before the raw-HCI addition.
            target.write_bytes(("\n".join(lines[:count]) + "\n").encode())
            run_script(postinst, "configure", staged)
            assert not target.exists()
        raw_hci = "%sudo ALL=(root) NOPASSWD: /usr/lib/marauder/raw-hci-advertise-session apple-juice hci[0-9]* [0-9a-f]* [0-9]* [0-9]* [0-9]* [0-9]*"
        target.write_bytes(("\n".join(lines[:3] + [raw_hci] + lines[3:]) + "\n").encode())
        run_script(postinst, "configure", staged)
        assert not target.exists()

        target.write_bytes(("\n".join(lines) + "\n# unexpected edit\n").encode())
        result = run_script(postinst, "configure", staged, check=False)
        assert result.returncode != 0 and "was modified" in result.stderr
        assert target.exists()
        target.write_text("# unrelated local rule\n")
        run_script(postinst, "configure", staged)
        assert target.exists()
        target.unlink()
        target.symlink_to(staged / "other-sudo-rule")
        result = run_script(postinst, "configure", staged, check=False)
        assert result.returncode != 0 and "symlink" in result.stderr
        target.unlink()
        run_script(postrm, "remove", staged)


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

        for name in ("radio-client", "radio-service"):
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
        smoke_scripts(preinst, postinst, postrm)
    print("Package payload and staged maintainer-script contracts passed")


if __name__ == "__main__":
    main()
