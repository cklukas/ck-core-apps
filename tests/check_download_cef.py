#!/usr/bin/env python3
"""Offline unit tests for download_cef.sh version selection and CLI flags."""

from __future__ import annotations

import hashlib
import json
import os
import subprocess
import sys
import tarfile
import tempfile
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
SCRIPT = REPO_ROOT / "download_cef.sh"


def run_script(index_path: Path, platform: str, *args: str, extra_env: dict[str, str] | None = None) -> subprocess.CompletedProcess[str]:
    env = os.environ.copy()
    env["CEF_INDEX_FILE"] = str(index_path)
    env["CEF_PLATFORM"] = platform
    env.pop("CEF_VERSION", None)
    if extra_env:
        env.update(extra_env)
    return subprocess.run(
        [str(SCRIPT), *args],
        env=env,
        text=True,
        capture_output=True,
        check=False,
    )


def run_resolve(index_path: Path, platform: str, *args: str, extra_env: dict[str, str] | None = None) -> subprocess.CompletedProcess[str]:
    return run_script(index_path, platform, "--dry-run", *args, extra_env=extra_env)


def build_synthetic_cef_archive(out_dir: Path, archive_name: str, mode: str, top_dir: str) -> str:
    """Create a minimal synthetic CEF tarball (.tar.xz or .tar.bz2) and return its SHA-1."""
    stage_src = out_dir / f"_src_{archive_name}"
    root = stage_src / top_dir
    (root / "include").mkdir(parents=True, exist_ok=True)
    (root / "include" / "cef_version.h").write_text(f"// {top_dir}\n", encoding="utf-8")
    (root / "Release").mkdir(parents=True, exist_ok=True)
    (root / "Release" / "libcef.so").write_text("fake-libcef", encoding="utf-8")
    (root / "Release" / "libvk_swiftshader.so").write_text("fake-swiftshader", encoding="utf-8")
    (root / "Debug").mkdir(parents=True, exist_ok=True)
    (root / "Debug" / "libcef.so").write_text("debug-must-be-excluded", encoding="utf-8")
    (root / "Resources").mkdir(parents=True, exist_ok=True)
    (root / "Resources" / "icudtl.dat").write_text("icu", encoding="utf-8")
    (root / "Resources" / "chrome_100_percent.pak").write_text("pak100", encoding="utf-8")
    (root / "Resources" / "locales").mkdir(parents=True, exist_ok=True)
    (root / "Release" / "locales").mkdir(parents=True, exist_ok=True)
    (root / "Release" / "locales" / "en-US.pak").write_text("en-us", encoding="utf-8")
    (root / "libcef_dll").mkdir(parents=True, exist_ok=True)
    (root / "libcef_dll" / "wrapper.cc").write_text("// wrapper\n", encoding="utf-8")

    archive_path = out_dir / archive_name
    with tarfile.open(archive_path, mode) as tf:
        tf.add(root, arcname=top_dir)

    return hashlib.sha1(archive_path.read_bytes()).hexdigest()


def make_build(
    cef_ver: str,
    chr_ver: str,
    filename: str,
    sha1: str,
    channel: str = "stable",
    file_type: str = "standard",
) -> dict:
    return {
        "channel": channel,
        "cef_version": cef_ver,
        "chromium_version": chr_ver,
        "files": [
            {
                "type": file_type,
                "name": filename,
                "sha1": sha1,
            }
        ],
    }


def main() -> int:
    fixture = {
        "linuxarm64": {
            "versions": [
                # Newer build date, older major version (.tar.xz like Spotify 156.0.34)
                make_build(
                    "156.0.34+g69a489b+chromium-156.0.8078.129",
                    "156.0.8078.129",
                    "cef_binary_156.0.34+g69a489b+chromium-156.0.8078.129_linuxarm64.tar.xz",
                    "sha1_156_34",
                ),
                # Higher major version, minimal-only (must be ignored)
                make_build(
                    "160.0.1+gaaaaaaa+chromium-160.0.9000.1",
                    "160.0.9000.1",
                    "cef_binary_160.0.1+gaaaaaaa+chromium-160.0.9000.1_linuxarm64_minimal.tar.bz2",
                    "sha1_160_min",
                    file_type="minimal",
                ),
                # Higher major version, beta channel (must be excluded by default)
                make_build(
                    "159.0.1+gbbbbbbb+chromium-159.0.8200.5",
                    "159.0.8200.5",
                    "cef_binary_159.0.1+gbbbbbbb+chromium-159.0.8200.5_linuxarm64_beta.tar.bz2",
                    "sha1_159_beta",
                    channel="beta",
                ),
                # Non-stable channel without _beta in filename (must be excluded by default)
                make_build(
                    "159.0.2+gccccccc+chromium-159.0.8200.9",
                    "159.0.8200.9",
                    "cef_binary_159.0.2+gccccccc+chromium-159.0.8200.9_linuxarm64.tar.bz2",
                    "sha1_159_dev",
                    channel="dev",
                ),
                # Highest stable version (multi-digit patch 10 > 7)
                make_build(
                    "158.0.10+g1010101+chromium-158.0.8127.120",
                    "158.0.8127.120",
                    "cef_binary_158.0.10+g1010101+chromium-158.0.8127.120_linuxarm64.tar.bz2",
                    "sha1_158_10_newer",
                ),
                # Duplicate version published earlier (lower priority tie-break)
                make_build(
                    "158.0.10+g1010101+chromium-158.0.8127.120",
                    "158.0.8127.120",
                    "cef_binary_158.0.10+g1010101+chromium-158.0.8127.120_linuxarm64_older.tar.bz2",
                    "sha1_158_10_older",
                ),
                # Older 158.0.7
                make_build(
                    "158.0.7+g8900448+chromium-158.0.8127.108",
                    "158.0.8127.108",
                    "cef_binary_158.0.7+g8900448+chromium-158.0.8127.108_linuxarm64.tar.bz2",
                    "sha1_158_7",
                ),
                # Older 158.0.1 (ensures --version 158.0.1 does not match 158.0.10)
                make_build(
                    "158.0.1+g1111111+chromium-158.0.8127.10",
                    "158.0.8127.10",
                    "cef_binary_158.0.1+g1111111+chromium-158.0.8127.10_linuxarm64.tar.bz2",
                    "sha1_158_1",
                ),
                # Older 156.0.33
                make_build(
                    "156.0.33+g4c04358+chromium-156.0.8078.114",
                    "156.0.8078.114",
                    "cef_binary_156.0.33+g4c04358+chromium-156.0.8078.114_linuxarm64.tar.bz2",
                    "sha1_156_33",
                ),
                # Double-digit major (ensure 158 > 99 numerically, not lexicographically)
                make_build(
                    "99.0.99+g9999999+chromium-99.0.4844.99",
                    "99.0.4844.99",
                    "cef_binary_99.0.99+g9999999+chromium-99.0.4844.99_linuxarm64.tar.bz2",
                    "sha1_99",
                ),
            ]
        },
        "linux64": {
            "versions": [
                make_build(
                    "156.0.34+g69a489b+chromium-156.0.8078.129",
                    "156.0.8078.129",
                    "cef_binary_156.0.34+g69a489b+chromium-156.0.8078.129_linux64.tar.xz",
                    "sha1_x64_156_34",
                ),
                make_build(
                    "158.0.7+g8900448+chromium-158.0.8127.108",
                    "158.0.8127.108",
                    "cef_binary_158.0.7+g8900448+chromium-158.0.8127.108_linux64.tar.bz2",
                    "sha1_x64_158_7",
                ),
            ]
        },
        "emptyplat": {
            "versions": []
        },
        "fallbackplat": {
            "versions": [
                make_build(
                    "156.0.34+g69a489b+chromium-156.0.8078.129",
                    "156.0.8078.129",
                    "cef_binary_156.0.34+g69a489b+chromium-156.0.8078.129_linuxarm64.tar.xz",
                    "sha1_fb_156",
                ),
                # Missing chromium_version field; must fall back to +chromium- in cef_version
                make_build(
                    "158.0.7+g8900448+chromium-158.0.8127.108",
                    "",
                    "cef_binary_158.0.7+g8900448+chromium-158.0.8127.108_linuxarm64.tar.bz2",
                    "sha1_fb_158",
                ),
                # Beta channel whose filename omits "_beta"
                make_build(
                    "159.0.5+g5555555+chromium-159.0.8300.1",
                    "159.0.8300.1",
                    "cef_binary_159.0.5+g5555555+chromium-159.0.8300.1_linuxarm64.tar.bz2",
                    "sha1_fb_159_beta",
                    channel="beta",
                ),
            ]
        },
    }

    with tempfile.TemporaryDirectory(prefix="ck-download-cef-test-") as td:
        index_path = Path(td) / "index.json"
        index_path.write_text(json.dumps(fixture), encoding="utf-8")

        # 1. Default linuxarm64 picks highest stable (158.0.10, newer tie-break), ignoring 156.0.34, 159 beta/dev, 160 minimal
        res = run_resolve(index_path, "linuxarm64")
        assert res.returncode == 0, f"expected 0, got {res.returncode}: {res.stderr}"
        assert res.stdout.strip() == "cef_binary_158.0.10+g1010101+chromium-158.0.8127.120_linuxarm64.tar.bz2\tsha1_158_10_newer", res.stdout

        # 2. Default linux64 picks 158.0.7 over earlier-listed 156.0.34
        res = run_resolve(index_path, "linux64")
        assert res.returncode == 0, f"expected 0, got {res.returncode}: {res.stderr}"
        assert res.stdout.strip() == "cef_binary_158.0.7+g8900448+chromium-158.0.8127.108_linux64.tar.bz2\tsha1_x64_158_7", res.stdout

        # 3. --version 156 selects highest 156.x (156.0.34 > 156.0.33)
        res = run_resolve(index_path, "linuxarm64", "--version", "156")
        assert res.returncode == 0, f"expected 0, got {res.returncode}: {res.stderr}"
        assert res.stdout.strip() == "cef_binary_156.0.34+g69a489b+chromium-156.0.8078.129_linuxarm64.tar.xz\tsha1_156_34", res.stdout

        # 4. CEF_VERSION env var pins exact version
        res = run_resolve(index_path, "linuxarm64", extra_env={"CEF_VERSION": "158.0.7"})
        assert res.returncode == 0, f"expected 0, got {res.returncode}: {res.stderr}"
        assert res.stdout.strip() == "cef_binary_158.0.7+g8900448+chromium-158.0.8127.108_linuxarm64.tar.bz2\tsha1_158_7", res.stdout

        # 5. --version beta allows beta builds
        res = run_resolve(index_path, "linuxarm64", "--version", "beta")
        assert res.returncode == 0, f"expected 0, got {res.returncode}: {res.stderr}"
        assert res.stdout.strip() == "cef_binary_159.0.1+gbbbbbbb+chromium-159.0.8200.5_linuxarm64_beta.tar.bz2\tsha1_159_beta", res.stdout

        # 6. --version 159 without "beta" does not match beta/dev builds
        res = run_resolve(index_path, "linuxarm64", "--version", "159")
        assert res.returncode != 0, f"expected failure for non-stable 159, got stdout={res.stdout!r}"

        # 7. Nonexistent version fails cleanly
        res = run_resolve(index_path, "linuxarm64", "--version", "999.0.0")
        assert res.returncode != 0, "expected failure for nonexistent version"

        # 8. Unknown platform fails cleanly
        res = run_resolve(index_path, "unknownarch")
        assert res.returncode != 0, "expected failure for unknown platform"

        # 9. Empty versions list fails cleanly
        res = run_resolve(index_path, "emptyplat")
        assert res.returncode != 0, "expected failure for empty platform"

        # 10. Numeric prefix pinning: --version 158.0.1 must match 158.0.1, NOT 158.0.10
        res = run_resolve(index_path, "linuxarm64", "--version", "158.0.1")
        assert res.returncode == 0, f"expected 0, got {res.returncode}: {res.stderr}"
        assert res.stdout.strip() == "cef_binary_158.0.1+g1111111+chromium-158.0.8127.10_linuxarm64.tar.bz2\tsha1_158_1", res.stdout

        # 11. Numeric prefix pinning: --version 156.0.3 must NOT match 156.0.34
        res = run_resolve(index_path, "linuxarm64", "--version", "156.0.3")
        assert res.returncode != 0, f"expected failure for 156.0.3, got stdout={res.stdout!r}"

        # 12. --version= form and Chromium version + git hash substring pinning
        res = run_resolve(index_path, "linuxarm64", "--version=158.0.8127.108")
        assert res.returncode == 0, f"expected 0, got {res.returncode}: {res.stderr}"
        assert res.stdout.strip() == "cef_binary_158.0.7+g8900448+chromium-158.0.8127.108_linuxarm64.tar.bz2\tsha1_158_7", res.stdout

        res = run_resolve(index_path, "linuxarm64", "--version", "g8900448")
        assert res.returncode == 0, f"expected 0, got {res.returncode}: {res.stderr}"
        assert res.stdout.strip() == "cef_binary_158.0.7+g8900448+chromium-158.0.8127.108_linuxarm64.tar.bz2\tsha1_158_7", res.stdout

        # 13. Fallback chromium_version parsing & channel-only beta matching
        res = run_resolve(index_path, "fallbackplat")
        assert res.returncode == 0, f"expected 0, got {res.returncode}: {res.stderr}"
        assert res.stdout.strip() == "cef_binary_158.0.7+g8900448+chromium-158.0.8127.108_linuxarm64.tar.bz2\tsha1_fb_158", res.stdout

        res = run_resolve(index_path, "fallbackplat", "--version", "beta")
        assert res.returncode == 0, f"expected 0, got {res.returncode}: {res.stderr}"
        assert res.stdout.strip() == "cef_binary_159.0.5+g5555555+chromium-159.0.8300.1_linuxarm64.tar.bz2\tsha1_fb_159_beta", res.stdout

        # 14. End-to-end offline download, SHA-1 verify, .tar.xz and .tar.bz2 extraction & staging
        archive_dir = Path(td) / "archives"
        archive_dir.mkdir()
        stage_dir = Path(td) / "stage_cef"

        xz_name = "cef_binary_156.0.34+g69a489b+chromium-156.0.8078.129_linuxarm64.tar.xz"
        xz_sha1 = build_synthetic_cef_archive(
            archive_dir, xz_name, "w:xz", "cef_binary_156.0.34+g69a489b+chromium-156.0.8078.129_linuxarm64"
        )
        bz2_name = "cef_binary_158.0.7+g8900448+chromium-158.0.8127.108_linuxarm64.tar.bz2"
        bz2_sha1 = build_synthetic_cef_archive(
            archive_dir, bz2_name, "w:bz2", "cef_binary_158.0.7+g8900448+chromium-158.0.8127.108_linuxarm64"
        )

        e2e_fixture = {
            "linuxarm64": {
                "versions": [
                    make_build("156.0.34+g69a489b+chromium-156.0.8078.129", "156.0.8078.129", xz_name, xz_sha1),
                    make_build("158.0.7+g8900448+chromium-158.0.8127.108", "158.0.8127.108", bz2_name, bz2_sha1),
                ]
            }
        }
        e2e_index = Path(td) / "e2e_index.json"
        e2e_index.write_text(json.dumps(e2e_fixture), encoding="utf-8")
        e2e_env = {
            "CEF_BASE_URL": f"file://{archive_dir}",
            "CEF_STAGE_DIR": str(stage_dir),
        }

        # Stage .tar.xz via --version 156
        res = run_script(e2e_index, "linuxarm64", "--version", "156", extra_env=e2e_env)
        assert res.returncode == 0, f".tar.xz staging failed: {res.stderr}\n{res.stdout}"
        assert (stage_dir / "include" / "include" / "cef_version.h").is_file()
        assert "156.0.34" in (stage_dir / "include" / "include" / "cef_version.h").read_text(encoding="utf-8")
        assert (stage_dir / "lib" / "libcef.so").read_text(encoding="utf-8") == "fake-libcef"
        assert (stage_dir / "lib" / "libvk_swiftshader.so").is_file()
        assert (stage_dir / "lib" / "icudtl.dat").is_file()
        assert (stage_dir / "resources" / "chrome_100_percent.pak").is_file()
        assert (stage_dir / "locales" / "en-US.pak").is_file()
        assert (stage_dir / "libcef_dll" / "wrapper.cc").is_file()

        # Idempotent skip when same version is already staged
        res = run_script(e2e_index, "linuxarm64", "--version", "156", extra_env=e2e_env)
        assert res.returncode == 0, f"idempotent skip failed: {res.stderr}"
        assert "already staged, skipping download" in res.stdout, res.stdout

        # Upgrade to highest stable (.tar.bz2 158.0.7) without --force
        res = run_script(e2e_index, "linuxarm64", extra_env=e2e_env)
        assert res.returncode == 0, f".tar.bz2 staging failed: {res.stderr}\n{res.stdout}"
        assert "158.0.7" in (stage_dir / "include" / "include" / "cef_version.h").read_text(encoding="utf-8")

        # SHA-1 mismatch must fail cleanly without clobbering staged 158.0.7
        bad_fixture = {
            "linuxarm64": {
                "versions": [
                    make_build("156.0.34+g69a489b+chromium-156.0.8078.129", "156.0.8078.129", xz_name, "0" * 40),
                ]
            }
        }
        bad_index = Path(td) / "bad_index.json"
        bad_index.write_text(json.dumps(bad_fixture), encoding="utf-8")
        res = run_script(bad_index, "linuxarm64", extra_env=e2e_env)
        assert res.returncode != 0, "expected SHA-1 mismatch failure"
        assert "SHA-1 checksum mismatch" in res.stderr, res.stderr
        assert "158.0.7" in (stage_dir / "include" / "include" / "cef_version.h").read_text(encoding="utf-8")

    print("check_download_cef: all assertions passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
