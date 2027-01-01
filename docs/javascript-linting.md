# FastLED JavaScript / TypeScript Linting

## What is linted

`ci/lint-js-fast` checks:
- TypeScript (`.ts`, `.tsx`) and module JavaScript under
  `src/platforms/wasm/compiler/` (excluding `node_modules`, `dist`, `vendor`)
- the TypeScript in `ci/docker_utils/avr8js/`

It runs ESLint, rejects `// @ts-nocheck` in the WASM frontend, and then
type-checks the frontend with `tsc --noEmit --project tsconfig.json`. Type
checking is skipped with a message if no `tsc` can be found.

## Setup (automatic)

```bash
# Installs everything including JavaScript linting
./install

# Or manually install just the JavaScript linter
uv run ci/setup-js-linting-fast.py
```

If ESLint is missing, `bash lint` runs the setup script itself and fails if the
setup fails.

Setup creates, under `.cache/js-tools/`:
- `node/` - Node.js binary
- `node_modules/` - ESLint installation
- `package.json` - package definition
- `.eslintrc.cjs` - copy of `src/platforms/wasm/compiler/.eslintrc.cjs`

## Running

```bash
# Full project lint (includes JavaScript)
bash lint

# JavaScript only
bash lint --js

# The lint script directly
bash ci/lint-js-fast
```

Results are fingerprint-cached (`ci/js_lint_cache.py`); set
`FASTLED_NO_FINGERPRINT=1` to bypass the cache.

## Configuration

Rules live in `src/platforms/wasm/compiler/.eslintrc.cjs`; edit that file, not
the copy in `.cache/js-tools/`. Errors include `no-debugger`, `no-eval`,
`no-unused-vars`, `no-undef`, `eqeqeq`, `no-var`, `prefer-const`, `radix`,
`no-redeclare`, `no-unreachable`, `no-promise-executor-return` and
`prefer-promise-reject-errors`. `complexity`, `max-len`, `prefer-template` and
`consistent-return` are warnings.

## Performance

Earlier measurements: about 0.9 seconds for JavaScript linting (53x faster than
the previous solution).

## Troubleshooting

### Linting tools missing
```bash
uv run ci/setup-js-linting-fast.py
bash ci/lint-js-fast
```

### Setup looks broken
```bash
rm -rf .cache/js-tools && uv run ci/setup-js-linting-fast.py
```
Check that `.cache/js-tools/node_modules/.bin/eslint` exists afterwards.

### Type checking skipped
Run `npm install` in `src/platforms/wasm/compiler/`.
