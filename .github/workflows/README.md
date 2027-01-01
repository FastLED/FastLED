# GitHub Actions for FastLED

This directory contains GitHub Actions workflows for the FastLED project. For which workflows run on pull requests, on `master` and nightly, see [CI modes](../../docs/CI_MODES.md).

## Claude Code Integration

### Workflow: `claude.yml`

This workflow runs [Claude Code](https://github.com/anthropics/claude-code-action) on GitHub issues.

#### When it runs

- A comment containing `@claude` is added to an issue (not a pull request), or
- An issue with `@claude` in its title or body is opened or assigned.

In both cases the issue must carry the `sanitized` label (see [issue sanitizer](../../docs/issue-sanitizer.md)) and the author must be a repository owner, member or collaborator. Pull request events are excluded on purpose, because the label does not cover review text added later.

Before running, the workflow waits briefly for any pending `sanitize_issues.yml` run and re-checks that the label is still present. It fails closed if not.

#### Setup

Add the repository secret `ANTHROPIC_API_KEY`. `GITHUB_TOKEN` is provided automatically.
