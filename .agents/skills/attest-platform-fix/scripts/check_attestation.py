"""Check a PR's hardware attestation and print the pinned admin-merge command."""

import argparse
import json
import re
import sys
from collections import Counter

from running_process import PIPE, RunningProcess


REPO = "FastLED/FastLED"
FIELDS = (
    "Commit",
    "Tree",
    "Board",
    "Commands",
    "Deploy",
    "Before",
    "After",
    "Host checks",
    "Not covered",
)
HEADING = "## Hardware attestation"
TITLE = re.compile(r"#+ .*hardware attestation", re.IGNORECASE)
# GitHub knows no role for anyone else, and answers that question with an error.
MEMBERS = {"OWNER", "MEMBER", "COLLABORATOR"}
MAINTAINER_ROLES = {"admin", "maintain"}
ELIGIBLE = ("src/", "tests/", "examples/AutoResearch/", "docs/", "agents/docs/")
# Every other type, such as .toml, .json, .cmake or .py, may configure a build.
SOURCE_SUFFIXES = (".h", ".hpp", ".c", ".cpp", ".S", ".ino", ".md")
FAILED = {"failure", "timed_out", "startup_failure", "action_required", "error"}
QUERY = """
query($number: Int!) {
  repository(owner: "FastLED", name: "FastLED") {
    pullRequest(number: $number) {
      state isDraft isCrossRepository baseRefName headRefOid reviewDecision mergeable changedFiles
      reviewThreads(first: 100) {
        pageInfo { hasNextPage }
        nodes { isResolved }
      }
      comments(last: 100) { nodes { author { login } authorAssociation editor { login } body } }
    }
  }
}
"""


def field(body: str, name: str) -> str:
    """Return the text after `name:` on its own line; empty if missing or repeated."""
    found = re.findall(rf"^{re.escape(name)}:[ \t]*(.*)$", body, re.MULTILINE)
    return found[0].strip() if len(found) == 1 else ""


def gh(*args: str) -> str:
    """Run `gh api` and return its output, or stop with its error."""
    result = RunningProcess.run(
        ["gh", "api", *args],
        stdout=PIPE,
        stderr=PIPE,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=60,
    )
    if result.returncode != 0:
        print(result.stderr, file=sys.stderr)
        sys.exit(2)
    return result.stdout


def changed_paths(files: list[dict]) -> list[str]:
    """Return every changed path, with the old name too when a file moved."""
    return [
        f[key] for f in files for key in ("filename", "previous_filename") if f.get(key)
    ]


def is_source(path: str) -> bool:
    """Tell source and docs from build files, including the unity build lists."""
    return (
        path.startswith(ELIGIBLE)
        and path.endswith(SOURCE_SUFFIXES)
        and not path.rpartition("/")[2].startswith("_build.")
        and not path.startswith("src/fl/build/")
    )


def attestation_comments(pr: dict) -> list[tuple[str, str]]:
    """Return author and text of every attestation by a member, oldest first.

    A comment that somebody else edited is not its author's word. It keeps its place
    without its text, so that an older attestation does not count again. That holds for
    any such comment, because the edit may have removed the heading; a new attestation
    solves it. For the same reason, any heading that names one is kept here.
    """
    return [
        (
            c["author"]["login"],
            c["body"].strip() if c["editor"] in (None, c["author"]) else HEADING,
        )
        for c in pr["comments"]["nodes"]
        if c["author"]
        and c["authorAssociation"] in MEMBERS
        and (c["editor"] not in (None, c["author"]) or TITLE.match(c["body"].lstrip()))
    ]


def is_maintainer(login: str) -> bool:
    """Ask GitHub for the role: membership alone does not make a maintainer."""
    role = json.loads(gh(f"repos/{REPO}/collaborators/{login}/permission"))
    return role["role_name"] in MAINTAINER_ROLES


def failures(commit: str) -> list[str]:
    """Name every check and status whose newest result on a commit is a failure."""
    base = f"repos/{REPO}/commits/{commit}"
    pages = json.loads(gh(f"{base}/check-runs?per_page=100", "--paginate", "--slurp"))
    results = [(c["name"], c["conclusion"]) for p in pages for c in p["check_runs"]]
    if len(results) != pages[0]["total_count"]:
        sys.exit("not every check run could be read; run the check again")
    # The combined status keeps only the newest result of each context.
    pages = json.loads(gh(f"{base}/status?per_page=100", "--paginate", "--slurp"))
    statuses = [(c["context"], c["state"]) for p in pages for c in p["statuses"]]
    if len(statuses) != pages[0]["total_count"]:
        sys.exit("not every commit status could be read; run the check again")
    results += statuses
    failed = [name for name, conclusion in results if conclusion in FAILED]
    if pages[0]["state"] in FAILED and not any(s in FAILED for _, s in statuses):
        failed.append("combined commit status")
    return sorted(failed)


def failed_attempts(commit: str) -> Counter[str]:
    """Count the failures of each name, including those a later run replaced."""
    base = f"repos/{REPO}/commits/{commit}"
    query = f"{base}/check-runs?filter=all&per_page=100"
    pages = json.loads(gh(query, "--paginate", "--slurp"))
    runs = [(c["name"], c["conclusion"]) for p in pages for c in p["check_runs"]]
    if len(runs) != pages[0]["total_count"]:
        sys.exit("not every check run could be read; run the check again")
    pages = json.loads(gh(f"{base}/statuses?per_page=100", "--paginate", "--slurp"))
    runs += [(c["context"], c["state"]) for page in pages for c in page]
    return Counter(name for name, conclusion in runs if conclusion in FAILED)


def without_infra(
    failed: list[str], excused: list[str], attempts: Counter[str]
) -> list[str]:
    """List every name that failed, also before a repeat passed.

    Leave out excused checks, but only names that failed exactly once.
    """
    names = sorted({*failed, *attempts})
    return [n for n in names if n not in excused or attempts[n] != 1]


def unexcused_failures(commit: str, excused: list[str]) -> list[str]:
    """Name every check that failed on a commit and is not a single, excused fault."""
    # Count last: a retry that fails in between must raise the count.
    newest = failures(commit)
    return without_infra(newest, excused, failed_attempts(commit))


def problems(
    pr: dict,
    files: list[dict],
    behind_by: int,
    failed_checks: list[str],
    maintainers: set[str],
) -> list[str]:
    """List every rule the PR breaks; an empty list means it may be merged."""
    found: list[str] = []
    if pr["state"] != "OPEN" or pr["isDraft"]:
        found.append("the PR is not open and ready for review")
    if pr["isCrossRepository"]:
        found.append("the PR comes from a fork, so its code has not been vetted")
    if pr["baseRefName"] != "master":
        found.append("the PR does not target master")
    if pr["mergeable"] != "MERGEABLE":
        found.append("GitHub has not confirmed that it merges without conflicts")
    if pr["reviewDecision"] == "CHANGES_REQUESTED":
        found.append("a reviewer has requested changes")
    threads = pr["reviewThreads"]
    if threads["pageInfo"]["hasNextPage"] or any(
        not t["isResolved"] for t in threads["nodes"]
    ):
        found.append("review threads are open, or there are too many to check")

    found += [f"the check '{name}' has failed" for name in failed_checks]

    paths = changed_paths(files)
    if len(files) != pr["changedFiles"]:
        found.append("not every changed file could be read")
    queue = [path for path in paths if not is_source(path)]
    if queue:
        found.append(f"these files need the merge queue: {', '.join(queue)}")
    if not any(p.startswith("src/") for p in paths):
        found.append("the PR changes nothing in src/")
    if behind_by:
        found.append(
            f"the branch lacks {behind_by} commits of master: merge it and test again"
        )

    attestations = [
        body for login, body in attestation_comments(pr) if login in maintainers
    ]
    if not attestations:
        found.append("a maintainer has not posted a '## Hardware attestation' comment")
        return found
    latest = attestations[-1]
    if latest.splitlines()[0].strip() != HEADING:
        found.append(f"the newest attestation is not titled exactly '{HEADING}'")
    missing = [name for name in FIELDS if not field(latest, name)]
    if missing:
        found.append(f"the attestation lacks or repeats: {', '.join(missing)}")
    if field(latest, "Commit").strip("`") != pr["headRefOid"]:
        found.append("the attested commit is not the PR's current head")
    if field(latest, "Tree").lower() != "clean":
        found.append("the attested tree was not clean")
    return found


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pr", type=int)
    parser.add_argument(
        "--infra-failure",
        action="append",
        default=[],
        metavar="CHECK",
        help="a failed check whose log shows a runner or network fault",
    )
    args = parser.parse_args()
    raw = gh("graphql", "-f", f"query={QUERY}", "-F", f"number={args.pr}")
    pr = json.loads(raw)["data"]["repository"]["pullRequest"]
    pages = gh(f"repos/{REPO}/pulls/{args.pr}/files", "--paginate", "--slurp")
    files = [f for page in json.loads(pages) for f in page]
    compare = json.loads(gh(f"repos/{REPO}/compare/master...{pr['headRefOid']}"))
    failed = unexcused_failures(pr["headRefOid"], args.infra_failure)
    authors = {login for login, _ in attestation_comments(pr)}
    maintainers = {login for login in authors if is_maintainer(login)}
    found = problems(pr, files, compare["behind_by"], failed, maintainers)
    if found:
        print(f"PR #{args.pr} may not be merged past the queue:")
        for item in found:
            print(f"  - {item}")
        return 1
    print("Right now, the rules this script can check hold. The command below pins")
    print("only the commit: run this check again if you do not merge at once.")
    print(
        f"gh pr merge {args.pr} --repo {REPO} --squash --admin "
        f"--match-head-commit {pr['headRefOid']}"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
