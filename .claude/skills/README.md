# Generated - do not edit

Claude Code only reads skills from `.claude/skills/`, and this repo bans
symlinks, so this directory is a copy of `.agents/skills/` (the canonical
skills, read natively by Codex and Antigravity). Edit the skill there and
run `uv run python ci/agent_config.py`. `bash lint` fails on drift.
