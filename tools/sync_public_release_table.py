#!/usr/bin/env python3
"""Refresh only the generated README release table; never promote runtime evidence."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
from datetime import datetime, timezone
from pathlib import Path
from urllib.request import Request, urlopen

ROOT = Path(__file__).resolve().parents[1]
REPO = "https://github.com/VrUaCom/DMC-Native-Reader"
API = "https://api.github.com/repos/VrUaCom/DMC-Native-Reader/releases"
START = "<!-- BEGIN GENERATED PUBLIC RELEASES -->"
END = "<!-- END GENERATED PUBLIC RELEASES -->"
TAG = re.compile(r"(android|windows|linux|ios|macos)-[A-Za-z0-9_.-]+")
ASSET = re.compile(r"[A-Za-z0-9_.-]+\.(apk|zip|ipa|tar\.gz|appimage|dmg|pkg)", re.I)
PLATFORMS = {"android": "Android", "windows": "Windows", "linux": "Linux", "ios": "iOS", "macos": "macOS"}
MAX_BYTES = 256 * 1024 * 1024


def fetch_releases():
    headers = {"Accept": "application/vnd.github+json", "User-Agent": "DMC-Native-Reader-discovery"}
    if os.environ.get("GH_TOKEN"):
        headers["Authorization"] = "Bearer " + os.environ["GH_TOKEN"]
    result = []
    for page in range(1, 11):
        with urlopen(Request(API + f"?per_page=100&page={page}", headers=headers), timeout=30) as response:
            batch = json.load(response)
        if not isinstance(batch, list):
            raise ValueError("Expected GitHub release list")
        result.extend(batch)
        if len(batch) < 100:
            return result
    raise ValueError("Pagination bound exceeded")


def select(releases):
    selected = {}
    for rel in sorted(releases, key=lambda r: (r.get("published_at") or "", r.get("tag_name") or ""), reverse=True):
        tag = rel.get("tag_name")
        match = TAG.fullmatch(tag) if isinstance(tag, str) else None
        if rel.get("draft") or not match or not rel.get("published_at"):
            continue
        platform = match.group(1)
        if platform in selected:
            continue
        assets = []
        names = set()
        for asset in rel.get("assets", []):
            name = asset.get("name")
            if asset.get("state") != "uploaded" or not isinstance(name, str) or not ASSET.fullmatch(name):
                continue
            url = REPO + "/releases/download/" + tag + "/" + name
            if asset.get("browser_download_url") != url or name in names:
                raise ValueError("Invalid or duplicate release asset")
            if type(asset.get("size")) is not int or asset["size"] <= 0:
                raise ValueError("Invalid asset size")
            names.add(name)
            assets.append(asset)
        if assets:
            selected[platform] = (rel, sorted(assets, key=lambda a: a["name"]))
    if not selected:
        raise ValueError("No recognized public packages; refusing to erase table")
    return selected


def boundary(platform, rel):
    tag = rel["tag_name"]
    if platform == "ios" and "unsigned" in tag:
        return "Unsigned; signing required"
    if "preview" in tag:
        return "Technical preview"
    if platform == "android" and tag == "android-v151-1.0.124":
        return "Device-test APK; no physical-phone acceptance claimed"
    if rel.get("prerelease"):
        return "GitHub prerelease; check notes"
    return "Public release; check notes and validation"


def render(selected):
    lines = [START, "| Platform | Most recently published package-bearing tag | Files | Release boundary |",
             "| --- | --- | ---: | --- |"]
    for key, name in PLATFORMS.items():
        if key not in selected:
            lines.append(f"| {name} | No recognized public package | — | Not established |")
            continue
        rel, assets = selected[key]
        tag = rel["tag_name"]
        lines.append(f"| {name} | [{tag}]({REPO}/releases/tag/{tag}) | {len(assets)} | {boundary(key, rel)} |")
    return "\n".join(lines + [END])


def replace_block(document, block):
    if document.count(START) != 1 or document.count(END) != 1:
        raise ValueError("Expected exactly one generated block")
    left, right = document.index(START), document.index(END)
    if right <= left:
        raise ValueError("Reversed generated block")
    return document[:left] + block + document[right + len(END):]


def timestamp():
    return datetime.now(timezone.utc).isoformat()


def audit_identity(rel, asset):
    # Include mutable-release identity as well as digest and size.
    return json.dumps([rel["tag_name"], asset["name"], asset.get("id"),
                       asset.get("updated_at"), asset["size"], asset.get("digest")],
                      separators=(",", ":"))


def audit_key(selected):
    keys = sorted(audit_identity(rel, asset)
                  for rel, assets in selected.values() for asset in assets)
    return hashlib.sha256(json.dumps(keys).encode()).hexdigest()


def download_metrics(releases):
    rows = []
    for rel in releases:
        tag = rel.get("tag_name")
        match = TAG.fullmatch(tag) if isinstance(tag, str) else None
        if rel.get("draft") or not match:
            continue
        for asset in rel.get("assets", []):
            name = asset.get("name")
            count = asset.get("download_count")
            if (asset.get("state") == "uploaded" and isinstance(name, str)
                    and ASSET.fullmatch(name) and type(count) is int and count >= 0):
                rows.append({"platform": match.group(1), "tag": tag, "asset": name,
                             "asset_id": asset.get("id"), "download_count": count})
    return {"captured_at": timestamp(),
            "scope": "Raw GitHub package downloads before this audit; includes CI, repeat downloads and maintainer activity; not unique users.",
            "total": sum(row["download_count"] for row in rows), "assets": rows}


def read_receipts(path):
    if not path or not path.exists():
        return {}
    data = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(data, dict):
        raise ValueError("Invalid audit cache")
    return data


def verify(selected, receipts=None):
    """Verify changed package bytes; distinguish fresh verification and cached evidence."""
    receipts = receipts if receipts is not None else {}
    results = []
    for platform, (rel, assets) in selected.items():
        for asset in assets:
            expected = asset.get("digest")
            row = {"platform": platform, "tag": rel["tag_name"], "asset": asset["name"], "size": asset["size"]}
            if asset["size"] > MAX_BYTES or not isinstance(expected, str) or not re.fullmatch(r"sha256:[a-f0-9]{64}", expected):
                row["status"] = "skipped-size-or-missing-digest"
                results.append(row)
                continue
            key = audit_identity(rel, asset)
            previous = receipts.get(key)
            if (isinstance(previous, dict) and previous.get("sha256") == expected[7:]
                    and previous.get("size") == asset["size"]
                    and isinstance(previous.get("verified_at"), str)
                    and previous["verified_at"]):
                row.update(status="cached-verified", sha256=previous["sha256"],
                           verified_at=previous["verified_at"], download_attempted=False)
                results.append(row)
                continue
            row["download_attempted"] = True
            digest = hashlib.sha256()
            count = 0
            with urlopen(Request(asset["browser_download_url"], headers={"User-Agent": "DMC-Native-Reader-byte-audit"}), timeout=60) as response:
                while chunk := response.read(1024 * 1024):
                    count += len(chunk)
                    if count > asset["size"] or count > MAX_BYTES:
                        raise ValueError("Downloaded bytes exceed declared bounds")
                    digest.update(chunk)
            row["sha256"] = digest.hexdigest()
            row["status"] = "verified" if count == asset["size"] and expected == "sha256:" + row["sha256"] else "mismatch"
            if row["status"] == "verified":
                row["verified_at"] = timestamp()
                receipts[key] = {"sha256": row["sha256"], "size": count,
                                 "verified_at": row["verified_at"]}
            results.append(row)
    return results


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--write", action="store_true")
    parser.add_argument("--verify-report", type=Path)
    parser.add_argument("--prepare", type=Path, help="Save one API snapshot and print the immutable audit key")
    parser.add_argument("--snapshot", type=Path, help="Use the prepared snapshot rather than refetching")
    parser.add_argument("--metrics-report", type=Path)
    parser.add_argument("--receipts", type=Path)
    args = parser.parse_args()
    if not any((args.write, args.verify_report, args.prepare, args.metrics_report)):
        parser.error("select a generation, preparation, verification or metrics mode")
    releases = json.loads(args.snapshot.read_text(encoding="utf-8")) if args.snapshot else fetch_releases()
    selected = select(releases)
    if args.prepare:
        args.prepare.write_text(json.dumps(releases), encoding="utf-8")
        print(audit_key(selected))
    metrics = download_metrics(releases) if args.metrics_report else None
    if metrics is not None:
        args.metrics_report.write_text(json.dumps(metrics, indent=2) + "\n", encoding="utf-8")
    if args.verify_report:
        receipts = read_receipts(args.receipts)
        results = verify(selected, receipts)
        attempted = sum(row.get("download_attempted", False) for row in results)
        args.verify_report.write_text(json.dumps({"scope": "Downloaded byte identity or cached past verification, not runtime acceptance",
                                                "audit_download_attempts": attempted, "assets": results}, indent=2) + "\n")
        if metrics is not None:
            metrics["audit_download_attempts_this_run"] = attempted
            args.metrics_report.write_text(json.dumps(metrics, indent=2) + "\n", encoding="utf-8")
        if any(row["status"] == "mismatch" for row in results):
            raise SystemExit("Release asset SHA-256 or size mismatch")
        if args.receipts:
            args.receipts.parent.mkdir(parents=True, exist_ok=True)
            active = {audit_identity(rel, asset) for rel, assets in selected.values() for asset in assets}
            args.receipts.write_text(json.dumps({key: value for key, value in receipts.items() if key in active}, indent=2) + "\n", encoding="utf-8")
    if args.write:
        path = ROOT / "README.md"
        old = path.read_text(encoding="utf-8")
        new = replace_block(old, render(selected))
        if new != old:
            path.write_text(new, encoding="utf-8")
            print("Generated public release table changed.")
        else:
            print("Generated public release table unchanged.")


if __name__ == "__main__":
    main()
