# FastLED Release howto

*Pushing a fastled release, the short version, last updated May 2024*

## How to release (automated)

1. Make sure `release_notes.md` opens with a `FastLED X.Y.Z (Next Release)` section holding the notes.
2. `bash release prepare --pr` (add `minor` or `major` for a bigger step; default is `patch`). It bumps every version string one step past the newest tag, makes the notes heading final, and opens a `Rev X.Y.Z` PR.
3. Review and merge that PR. Merging does not create the release.
4. Right after the merge, start the attempt from a clean checkout of the merged commit. `<sha>` is always the full 40-character commit SHA:

   ```bash
   export GH_TOKEN=... GITHUB_REPOSITORY=FastLED/FastLED
   uv run python ci/release_gate.py start --sha <sha>
   uv run python ci/release_gate.py dispatch-full --attempt <issue> --sha <sha>
   ```

   `start` pins the commit on a `release-candidate/` branch and opens the issue that records the attempt. Other PRs can keep merging to `master` meanwhile, as long as none of them changes the version.
5. Wait for those runs to finish. If some fail for reasons outside the code, run `dispatch-full` again: it dispatches only what has not passed. If the code needs a fix, close the issue, merge the fix, and start a new attempt from the new commit.
6. Run the `release` workflow on `master` with that issue number and SHA, first with `dry_run` on, then off. It tags the commit, creates the GitHub release from the notes, and closes the issue. The Arduino index picks up the tag.

   If a change under `.github/workflows/` merged after `start`, GitHub does not let the workflow create the tag and that step fails. Create it with the command below, from a checkout of the candidate commit. It makes the same checks first. Then run the workflow again. Your token needs the `workflow` scope.

   ```bash
   uv run python ci/release_gate.py tag --attempt <issue> --sha <sha>
   ```
7. `bash release status` until every row shows the new version, then announce it on the subreddit.

**Never create or push a release tag any other way.** A tag that skips these steps publishes a commit nobody has proven. See [CI modes](docs/CI_MODES.md) for what the gate checks.

## Release helper script

`bash release` (see `ci/release.py`) uploads nothing itself:

  * `bash release check` -- the version strings agree and match the newest tag. `--releasing` is the release-PR state: exactly one step ahead, notes heading final. `bash lint` runs this check.
  * `bash release prepare [patch|minor|major] [--pr]` -- write the next version everywhere; with `--pr`, branch, commit, push and open the PR.
  * `bash release notes X.Y.Z` -- print that version's section of `release_notes.md`.
  * `bash release status` -- what the newest tag, GitHub Releases, the Arduino index and the package registry each have.

**Why master must not run ahead of the newest tag:** the package registry's crawler publishes whatever version `library.json` / `library.properties` show on the default branch. No tag or GitHub release triggers it; a tag named after the version only decides which tree it packages. So the version moves only in the release PR, and the attempt should start as soon as that PR merges.

## Example

https://github.com/FastLED/FastLED/commit/4444758ffaf853ba4f8deb973532548c9c1ee231

## What the release PR changes

`bash release prepare` makes these edits. They are listed so you can review them, or make them by hand if it fails.

### 1. Prepare Release Notes
Before starting the version update, ensure `release_notes.md` has an entry for the new version at the top of the file with:
- Version number as a header (e.g., `FastLED 3.10.3`)
- Major changes and fixes since the last release
- Each change should be well-documented with bullet points
- Include references to GitHub issues where applicable (e.g., `#2067`)
- Credit contributors when appropriate

### 2. Update Version Numbers
Update the version number in the following files:

#### library.json
- Find the `"version":` field (around line 41)
- Update to the new version (e.g., `"version": "3.10.3",`)

#### library.properties
- Find the `version=` line (line 2)
- Update to the new version (e.g., `version=3.10.3`)

#### src/FastLED.h
Three places need updating:
- Line ~20: `#define FASTLED_VERSION 3010003` (format: XYYYZZZZ where X=major, YYY=minor, ZZZ=patch)
- Line ~24: `#pragma message "FastLED version 3.010.003"`
- Line ~26: `#warning FastLED version 3.010.003  (Not really a warning, just telling you here.)`

#### docs/Doxyfile
- Find `PROJECT_NUMBER` (around line 51)
- Update to the new version (e.g., `PROJECT_NUMBER = 3.10.3`)

### 3. Announce the Release
Post on the FastLED subreddit (r/FastLED) with:
- Version number
- Highlights of major changes
- Thanks to contributors
- Link to the GitHub release 
