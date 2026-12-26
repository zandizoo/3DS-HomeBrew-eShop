#!/usr/bin/env python3
"""Find licensed 3DS homebrew with .cia/.3dsx releases and write index.json."""
import json, os, time, urllib.error, urllib.parse, urllib.request
from datetime import datetime, timezone
from pathlib import Path

API = "https://api.github.com"
TOKEN = os.getenv("GITHUB_TOKEN")
MAX_CHECKS = int(os.getenv("MAX_CHECKS", "700" if TOKEN else "20"))
RECHECK_DAYS = 7
FILE_TYPES = ("cia", "3dsx")
LICENSES = {"MIT", "Apache-2.0", "GPL-2.0", "GPL-3.0", "LGPL-2.1", "LGPL-3.0",
            "AGPL-3.0", "BSD-2-Clause", "BSD-3-Clause", "MPL-2.0", "Zlib",
            "Unlicense", "CC0-1.0", "ISC", "BSL-1.0", "0BSD", "WTFPL"}
QUERIES = ["topic:3ds-homebrew", "topic:nintendo-3ds", "topic:3ds", "topic:libctru",
           "3ds homebrew in:name,description"]

class RateLimited(Exception):
    pass

def get(path):
    """GET from the GitHub API. Returns None if not found or unavailable."""
    headers = {"Accept": "application/vnd.github+json", "User-Agent": "3ds-index-crawler"}
    if TOKEN:
        headers["Authorization"] = f"Bearer {TOKEN}"
    try:
        req = urllib.request.Request(API + path, headers=headers)
        with urllib.request.urlopen(req, timeout=30) as r:
            return json.load(r)
    except urllib.error.HTTPError as e:
        limited = e.headers.get("x-ratelimit-remaining") == "0" or e.headers.get("retry-after")
        if e.code == 429 or (e.code == 403 and limited):
            raise RateLimited
        if e.code in (404, 451, 403):
            return None
        raise

def read_list(name):
    p = Path(name)
    if not p.exists():
        return set()
    lines = (l.split("#")[0].strip().lower() for l in p.read_text(encoding="utf-8").splitlines())
    return {l for l in lines if l}

def meta(repo):
    return {"full_name": repo["full_name"], "name": repo["name"],
            "author": repo["owner"]["login"],
            "description": (repo.get("description") or "")[:200],
            "license": (repo.get("license") or {}).get("spdx_id"),
            "pushed_at": repo.get("pushed_at"), "stars": repo.get("stargazers_count", 0)}

def discover(cache, include):
    try:
        for q in QUERIES:
            for page in range(1, 11):  # search stops at 1,000 results
                query = urllib.parse.urlencode({"q": q, "per_page": 100, "page": page, "sort": "updated"})
                data = get(f"/search/repositories?{query}")
                time.sleep(2.5 if TOKEN else 7)  # search has its own rate limit
                items = (data or {}).get("items", [])
                for repo in items:
                    cache.setdefault(repo["full_name"].lower(), {})["meta"] = meta(repo)
                if len(items) < 100:
                    break
        for name in include:
            repo = get(f"/repos/{name}")
            if repo:
                cache.setdefault(repo["full_name"].lower(), {})["meta"] = meta(repo)
    except RateLimited:
        print("Rate limited during search; continuing with what we have.")

def check_releases(cache, block):
    now = time.time()
    due = [(k, v) for k, v in cache.items()
           if k not in block and v["meta"]["license"] in LICENSES
           and (v.get("seen_push") != v["meta"]["pushed_at"]
                or now - v.get("checked", 0) > RECHECK_DAYS * 86400)]
    due.sort(key=lambda kv: (kv[1].get("checked", 0), -kv[1]["meta"]["stars"]))
    done = 0
    try:
        for key, item in due[:MAX_CHECKS]:
            rel = get(f"/repos/{item['meta']['full_name']}/releases/latest")
            files = []
            for a in (rel or {}).get("assets", []):
                ext = a["name"].rsplit(".", 1)[-1].lower()
                if ext in FILE_TYPES:
                    files.append({"type": ext, "filename": a["name"],
                                  "url": a["browser_download_url"], "size": a["size"]})
            item.update(files=files, version=rel["tag_name"] if rel else None,
                        checked=now, seen_push=item["meta"]["pushed_at"])
            done += 1
    except RateLimited:
        print("Rate limited; the rest will be checked next run.")
    print(f"Checked {done} of {len(due)} repos due.")

def main():
    cache_path = Path("cache.json")
    cache = json.loads(cache_path.read_text(encoding="utf-8")) if cache_path.exists() else {}
    include, block, verified = map(read_list, ("include.txt", "block.txt", "verified.txt"))
    discover(cache, include)
    check_releases(cache, block)

    apps = []
    for key, item in cache.items():
        m = item["meta"]
        if key in block or m["license"] not in LICENSES or not item.get("files"):
            continue
        apps.append({"name": m["name"], "repo": m["full_name"], "author": m["author"],
                     "description": m["description"], "license": m["license"],
                     "version": item["version"], "verified": key in verified,
                     "files": item["files"]})
    apps.sort(key=lambda a: (a["name"].lower(), a["repo"].lower()))
    index = {"format": 1, "updated": datetime.now(timezone.utc).isoformat(timespec="seconds"),
             "apps": apps}
    cache_path.write_text(json.dumps(cache, separators=(",", ":")), encoding="utf-8")
    old = Path("index.json")
    # leave the file untouched when no app changed, so the 3DS sees no update
    if not old.exists() or json.loads(old.read_text(encoding="utf-8"))["apps"] != apps:
        Path("index.json").write_text(json.dumps(index, separators=(",", ":"), ensure_ascii=False), encoding="utf-8")
    print(f"Wrote {len(apps)} apps from {len(cache)} repos.")

if __name__ == "__main__":
    main()
