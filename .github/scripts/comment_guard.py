"""Hide comments that tell people to download and run something (scam "fix" commands).

Run by .github/workflows/comment-guard.yml on new and edited issue / pull request comments and on new
issues. A comment from someone outside the project whose text matches one of PATTERNS is hidden as
spam and answered with a short warning in Chinese and English. A matching issue body can't be hidden,
so it only gets the warning. The repository owner gets GitHub's usual notification and can unhide a
comment that was hidden by mistake.

Usage: python comment_guard.py <event name> <event payload json> [--dry-run]
The token is read from GH_TOKEN. --dry-run prints what would be done and calls nothing.
"""

import json
import os
import re
import sys
import urllib.request

# Commands that download and run something, and links to programs or archives outside the project.
PATTERNS = [
    r"\biex\b",
    r"invoke-expression",
    r"\birm\b",
    r"invoke-restmethod",
    r"invoke-webrequest",
    r"\biwr\b",
    r"downloadstring|downloadfile|downloaddata",
    r"frombase64string",
    r"\b(curl|wget)\b[^\n]*\|\s*(sudo\s+)?(ba|z)?sh\b",
    r"powershell(\.exe)?[^\n]*\s-(e|ec|enc|encodedcommand)\s+[A-Za-z0-9+/=]{16,}",
    r"\bmshta\b|certutil[^\n]*-urlcache|\bbitsadmin\b|\bregsvr32\b[^\n]*/i:http",
    r"https?://\S+?\.(zip|rar|7z|exe|msi|scr|bat|cmd|ps1|vbs|hta)(\b|$)",
]
# Links that may point at programs or archives: the project's own releases and mirror, and files
# people attach to GitHub issues (logs).
ALLOWED_LINKS = [
    r"https?://github\.com/dd1000001000/",
    r"https?://github\.com/user-attachments/",
    r"https?://(www\.)?modelscope\.cn/models/dd1000001000/",
]
# People whose comments are never checked (the maintainer's own diagnostic commands).
TRUSTED = {"OWNER", "MEMBER", "COLLABORATOR"}

WARNING = (
    "⚠️ 上面一条评论让人从网上下载并运行命令或程序，已被自动隐藏。**不要运行它。**"
    "知意不会让你从网上下载并运行任何脚本或程序；只有维护者 dd1000001000 本人请你运行的排查命令才是真的。\n\n"
    "⚠️ The comment above asks people to download and run a command or program, so it was hidden "
    "automatically. **Do not run it.** Zhiyi never asks you to download and run a script or program "
    "from the internet; only diagnostic commands requested by the maintainer dd1000001000 are genuine."
)
ISSUE_WARNING = (
    "⚠️ 这个 issue 的正文让人从网上下载并运行命令或程序。**不要运行它。**"
    "知意不会让你从网上下载并运行任何脚本或程序。\n\n"
    "⚠️ This issue asks people to download and run a command or program. **Do not run it.** "
    "Zhiyi never asks you to download and run a script or program from the internet."
)


# The warning our own issue templates put at the top quotes such a command; it is not one.
TEMPLATE_WARNING = re.compile(r"^>.*(知意不会|Zhiyi never asks|修复命令|fix\" commands|\[!WARNING\]).*$", re.MULTILINE)


def suspicious(text):
    text = TEMPLATE_WARNING.sub(" ", text or "")
    for allowed in ALLOWED_LINKS:
        text = re.sub(allowed + r"\S*", " ", text, flags=re.IGNORECASE)
    return any(re.search(p, text, flags=re.IGNORECASE) for p in PATTERNS)


def call(url, body, token):
    request = urllib.request.Request(
        url,
        data=json.dumps(body).encode("utf-8"),
        headers={
            "Authorization": "Bearer " + token,
            "Accept": "application/vnd.github+json",
            "Content-Type": "application/json",
        },
        method="POST",
    )
    with urllib.request.urlopen(request, timeout=30) as response:
        result = json.loads(response.read().decode("utf-8") or "{}")
    if result.get("errors"):
        raise RuntimeError(result["errors"])
    return result


def plan(event, payload):
    """The actions for one event: a list of ("hide", node id) and ("reply", comments url, text)."""
    if event == "issue_comment":
        comment = payload.get("comment") or {}
        if comment.get("author_association") in TRUSTED or not suspicious(comment.get("body")):
            return []
        # An edit only counts when the text before it was fine (the comment was not hidden yet).
        if payload.get("action") == "edited":
            before = ((payload.get("changes") or {}).get("body") or {}).get("from")
            if before is None or suspicious(before):
                return []
        return [("hide", comment["node_id"]), ("reply", payload["issue"]["comments_url"], WARNING)]
    if event == "issues":
        issue = payload.get("issue") or {}
        if issue.get("author_association") in TRUSTED or not suspicious(issue.get("body")):
            return []
        return [("reply", issue["comments_url"], ISSUE_WARNING)]
    return []


def main(argv):
    if len(argv) < 3:
        print(__doc__)
        return 2
    event, path = argv[1], argv[2]
    dry_run = "--dry-run" in argv[3:]
    with open(path, encoding="utf-8") as f:
        payload = json.load(f)
    actions = plan(event, payload)
    if not actions:
        print("nothing to do")
        return 0
    token = os.environ.get("GH_TOKEN", "")
    for action in actions:
        print(action[0], action[1])
        if dry_run:
            continue
        if action[0] == "hide":
            query = (
                "mutation($id: ID!) { minimizeComment(input: {subjectId: $id, classifier: SPAM})"
                " { minimizedComment { isMinimized } } }"
            )
            call("https://api.github.com/graphql", {"query": query, "variables": {"id": action[1]}}, token)
        else:
            call(action[1], {"body": action[2]}, token)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
