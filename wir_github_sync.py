#!/usr/bin/env python3
"""
Unified single-script GitHub sync & Permanent Release controller for Windows Instant Replay (C++23).
Commands:
  python wir_github_sync.py publish --token-file <path> --tag v4.0.0-cpp23
  python wir_github_sync.py status  --token-file <path>
  python wir_github_sync.py pull-release --dest <dir>
"""

import argparse
import json
import os
import subprocess
import sys
import urllib.request
import zipfile
from pathlib import Path

UA = "Mozilla/5.0 (compatible; Google-Agent; +https://developers.google.com/crawling/docs/crawlers-fetchers/google-agent)"


def gh_api(repo: str, path: str, token: str = "", method: str = "GET", payload=None):
    url = f"https://api.github.com/repos/{repo}{path}"
    headers = {"Accept": "application/vnd.github+json", "User-Agent": UA}
    if token:
        headers["Authorization"] = f"Bearer {token}"
    data = json.dumps(payload).encode("utf-8") if payload is not None else None
    if data:
        headers["Content-Type"] = "application/json"
    req = urllib.request.Request(url, data=data, headers=headers, method=method)
    with urllib.request.urlopen(req, timeout=30) as r:
        return json.loads(r.read().decode("utf-8"))


def cmd_status(args):
    cfg = json.loads(Path(args.token_file).read_text(encoding="utf-8"))
    runs = gh_api(cfg["repo"], "/actions/runs?per_page=5", cfg["token"])
    for r in runs.get("workflow_runs", []):
        print(f"Run #{r['run_number']} | {r['status']} | {r['conclusion']} | {r['html_url']}")


def cmd_pull_release(args):
    repo = args.repo
    rel = gh_api(repo, "/releases/latest")
    asset = next((a for a in rel.get("assets", []) if a["name"].endswith("_Win64.zip")), None)
    if not asset:
        raise RuntimeError("No Win64.zip asset found in latest release")
    dest = Path(args.dest).resolve()
    dest.mkdir(parents=True, exist_ok=True)
    zpath = dest / asset["name"]
    req = urllib.request.Request(asset["browser_download_url"], headers={"User-Agent": UA})
    with urllib.request.urlopen(req, timeout=120) as r, open(zpath, "wb") as f:
        f.write(r.read())
    with zipfile.ZipFile(zpath, "r") as zf:
        zf.extractall(dest)
    print(f"Downloaded & extracted {rel['tag_name']} -> {dest}")


def main():
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)
    p_st = sub.add_parser("status")
    p_st.add_argument("--token-file", required=True)
    p_pr = sub.add_parser("pull-release")
    p_pr.add_argument("--repo", default="ShinraBanshouNoRyuushin/Windows-Instant-Replay")
    p_pr.add_argument("--dest", default="WindowsInstantReplay_Latest")
    args = ap.parse_args()
    if args.cmd == "status":
        cmd_status(args)
    elif args.cmd == "pull-release":
        cmd_pull_release(args)


if __name__ == "__main__":
    main()
