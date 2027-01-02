# Stale Lock Detection and Recovery

## Problem

A build or test process that is killed (Ctrl+C, task manager, etc.) cannot
release its lock. Without recovery that lock would block later builds.

## How It Works

### Lock Database

Lock state is stored in a SQLite database: `.cache/locks.db` in the project, or
`~/.fastled/locks.db` for system-wide locks.
Each lock record contains: lock name, owner PID, lock mode (read/write), operation, hostname, acquisition time.

### Stale Detection Logic (`BuildLock._check_stale_lock`, `ci/util/build_lock.py`)

A lock is broken when either:

1. **All holder PIDs are dead** (`is_process_alive()` handles Unix and Windows), or
2. **Any holder has held the lock longer than the max-hold threshold**, even if
   it is still alive (treated as wedged). Override the threshold with the
   `FASTLED_LOCK_MAX_HOLD_S` environment variable.

### Recovery Process

1. **At acquisition start:** check whether the lock is stale
2. **During the acquisition wait:** check again every 1 second
3. **If stale:** remove the lock's holder rows from the database
4. **Retry acquisition** immediately

## Inspecting Locks

```bash
uv run python -m ci.util.lock_admin --list
uv run python -m ci.util.lock_admin --check "build:libfastled_build"
uv run python -m ci.util.lock_admin --clean-stale        # dead PIDs only
uv run python -m ci.util.lock_admin --force-unlock-all   # use with care
```

These commands read the project database. To inspect the system-wide locks, point
them at the other file:

```bash
FASTLED_LOCK_DB_PATH="$HOME/.fastled/locks.db" uv run python -m ci.util.lock_admin --list
```

## Testing

The tests are `ci/tests/test_stale_lock_recovery.py`,
`ci/tests/test_stale_lock_real_scenario.py` and `ci/tests/test_lock_database.py`:

```bash
uv run pytest ci/tests/test_stale_lock_recovery.py
```

## Edge Cases

1. **All holder PIDs dead:** stale
2. **A holder is alive and within the max-hold time:** active
3. **No holders in the database:** not locked

