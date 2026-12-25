"""Check a PR's hardware attestation and print the pinned admin-merge command."""

import argparse
import json
import re
import sys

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
TRUSTED = {"OWNER", "MEMBER", "COLLABORATOR"}
ELIGIBLE = (
    "src/",
    "tests/",
    "examples/AutoResearch/",
    "ci/autoresearch/",
    "ci/tests/",
    "docs/",
    "agents/docs/",
)
# Every other type, such as .toml, .json or .cmake, may configure a build.
SOURCE_SUFFIXES = (".h", ".hpp", ".c", ".cpp", ".S", ".ino", ".py", ".md")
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
      comments(last: 100) { nodes { authorAssociation body } }
    }
  }
}
"""


def field(body: str, name: str) -> str:
    """Return the text after `name:` on its own line, or an empty string."""
    match = re.search(rf"^{re.escape(name)}:[ \t]*(.*)$", body, re.MULTILINE)
    return match.group(1).strip() if match else ""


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
        path.endswith(SOURCE_SUFFIXES)
        and not path.rpartition("/")[2].startswith("_build.")
        and not path.startswith("src/fl/build/")
    )


def failures(commit: str) -> list[str]:
    """Name every failed check and status on a commit, once per failure."""
    base = f"repos/{REPO}/commits/{commit}"
    pages = json.loads(gh(f"{base}/check-runs?per_page=100", "--paginate", "--slurp"))
    results = [(c["name"], c["conclusion"]) for p in pages for c in p["check_runs"]]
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


def without_infra(failed: list[str], excused: list[str]) -> list[str]:
    """Drop excused checks, but keep a name that failed more than once."""
    return [n for n in failed if n not in excused or failed.count(n) > 1]


def problems(
    pr: dict, files: list[dict], master_paths: list[str], failed_checks: list[str]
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
    for path in paths:
        if not path.startswith(ELIGIBLE) or not is_source(path):
            found.append(f"{path} has to go through the merge queue")
    if not any(p.startswith("src/") for p in paths):
        found.append("the PR changes nothing in src/")
    directories = {p.rpartition("/")[0] for p in paths if p.startswith("src/")}
    if directories & {p.rpartition("/")[0] for p in master_paths}:
        found.append(
            "master has since changed the same directories: merge it and retest"
        )

    attestations = [
        c["body"]
        for c in pr["comments"]["nodes"]
        if c["authorAssociation"] in TRUSTED
        and c["body"].lstrip().startswith("## Hardware attestation")
    ]
    if not attestations:
        found.append("a maintainer has not posted a '## Hardware attestation' comment")
        return found
    latest = attestations[-1]
    missing = [name for name in FIELDS if not field(latest, name)]
    if missing:
        found.append(f"the attestation lacks: {', '.join(missing)}")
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
    # Reversed on purpose: this lists what master gained since the PR branched.
    compare = json.loads(gh(f"repos/{REPO}/compare/{pr['headRefOid']}...master"))
    if len(compare["files"]) >= 300:
        print("The branch is too far behind master: merge it and retest.")
        return 1
    master_paths = changed_paths(compare["files"])
    failed = without_infra(failures(pr["headRefOid"]), args.infra_failure)
    found = problems(pr, files, master_paths, failed)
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
