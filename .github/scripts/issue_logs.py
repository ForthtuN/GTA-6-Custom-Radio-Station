"""Copy log files attached to issues and comments into a folder (the issue-logs branch).

Called by .github/workflows/issue-logs.yml as: issue_logs.py <folder>
Everything in issues is written by other people: it is only searched for attachment links and saved as files,
never run, and only files from GitHub's own attachment links are downloaded.
"""
import json
import os
import re
import sys
import urllib.error
import urllib.request

REPO = os.environ["GITHUB_REPOSITORY"]
API = os.environ.get("GITHUB_API_URL", "https://api.github.com")
TOKEN = os.environ["GH_TOKEN"]
OUT = sys.argv[1]

# Files worth keeping: logs, settings and zipped logs. Anything else (pictures, videos) is left out.
KEEP = (".log", ".txt", ".ini", ".json", ".zip")
MAX_BYTES = 20 * 1024 * 1024
LINK = re.compile(
    r"https://github\.com/(?:user-attachments/files|" + re.escape(REPO) + r"/files)/(\d+)/([^\s)\]\"'<>]+)"
)


def api(path):
    req = urllib.request.Request(API + path, headers={
        "Authorization": "Bearer " + TOKEN,
        "Accept": "application/vnd.github+json",
        "X-GitHub-Api-Version": "2022-11-28",
    })
    with urllib.request.urlopen(req, timeout=60) as r:
        return json.load(r)


def pages(path):
    sep = "&" if "?" in path else "?"
    page = 1
    while True:
        items = api(f"{path}{sep}per_page=100&page={page}")
        yield from items
        if len(items) < 100:
            return
        page += 1


def safe(name):
    name = urllib.request.unquote(name).rsplit("/", 1)[-1]
    name = re.sub(r"[^A-Za-z0-9._-]+", "_", name).strip("._") or "file"
    return name[:120]


def download(url):
    # No token here: the attachment redirects to storage that must not get it.
    req = urllib.request.Request(url, headers={"User-Agent": "issue-logs"})
    with urllib.request.urlopen(req, timeout=120) as r:
        data = r.read(MAX_BYTES + 1)
    if len(data) > MAX_BYTES:
        raise ValueError(f"over {MAX_BYTES // (1024 * 1024)} MB")
    return data


def copy(number, text, who, where, when):
    """Save every attachment link in one issue body or comment."""
    saved = 0
    for file_id, raw_name in LINK.findall(text or ""):
        name = safe(raw_name)
        if not name.lower().endswith(KEEP):
            continue
        folder = os.path.join(OUT, f"issue-{number}")
        target = os.path.join(folder, f"{file_id}-{name}")
        if os.path.exists(target):
            continue
        url = re.search(r"https://github\.com/\S*?/" + file_id + r"/[^\s)\]\"'<>]+", text).group(0)
        try:
            data = download(url)
        except (urllib.error.URLError, ValueError, OSError) as e:
            print(f"#{number}: could not copy {name}: {e}")
            continue
        os.makedirs(folder, exist_ok=True)
        with open(target, "wb") as f:
            f.write(data)
        with open(os.path.join(folder, "index.txt"), "a", encoding="utf-8") as f:
            f.write(f"{file_id}-{name}\tposted by {who}\t{when}\t{where}\n")
        print(f"#{number}: copied {name} ({len(data)} bytes) from {who}")
        saved += 1
    return saved


def from_issue(issue):
    n = issue["number"]
    total = copy(n, issue.get("body"), issue["user"]["login"], issue["html_url"], issue["created_at"])
    if issue.get("comments"):
        for c in pages(f"/repos/{REPO}/issues/{n}/comments"):
            total += copy(n, c.get("body"), c["user"]["login"], c["html_url"], c["created_at"])
    return total


def main():
    event_name = os.environ["GITHUB_EVENT_NAME"]
    with open(os.environ["GITHUB_EVENT_PATH"], encoding="utf-8") as f:
        event = json.load(f)
    total = 0
    if event_name == "issues":
        issue = event["issue"]
        total = copy(issue["number"], issue.get("body"), issue["user"]["login"], issue["html_url"], issue["created_at"])
    elif event_name == "issue_comment":
        c = event["comment"]
        total = copy(event["issue"]["number"], c.get("body"), c["user"]["login"], c["html_url"], c["created_at"])
    else:
        state = os.environ.get("SCAN_STATE") or "open"
        for issue in pages(f"/repos/{REPO}/issues?state={state}"):
            total += from_issue(issue)
    print(f"{total} new file(s) copied")


main()
