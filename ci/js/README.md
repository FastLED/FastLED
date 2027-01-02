# FastLED JavaScript Linting Tools

This directory contains JavaScript linting tools for the FastLED project, using Node.js + ESLint for **fast** JavaScript validation.


### Via Main Lint Script (Recommended)

```bash
# JavaScript linting is included by default (fast only!)
bash lint
```

## Setup

The fast JavaScript linter is automatically installed during project setup:

```bash
# Installs everything including fast JS linting
./install
```

Or manually install just the JavaScript linter:

```bash
uv run ci/setup-js-linting-fast.py
```

This will:
- Download the Node.js binary to `.cache/js-tools/node/`
- Install ESLint to `.cache/js-tools/node_modules/`
- Copy `src/platforms/wasm/compiler/.eslintrc.cjs` to `.cache/js-tools/`

The lint script itself is `ci/lint-js-fast` (tracked in git). It runs ESLint and
TypeScript type checking.

## Philosophy: Fast Only

There is one JavaScript linter (Node.js + ESLint, about 0.9 seconds) and no slow
fallback. If ESLint is missing, `bash lint` runs the setup script and fails if
the setup fails.

## Configuration

The rules live in `src/platforms/wasm/compiler/.eslintrc.cjs`. They include
`no-debugger`, `no-eval`, `no-unused-vars`, `no-undef`, `eqeqeq`, `no-var`,
`prefer-const` and `radix` as errors, plus warnings such as `complexity` and
`max-len`.

## Integration

JavaScript linting is included by default in `bash lint`.

## Performance

- **Fast linting**: ~0.9 seconds (53x faster than previous solution)
- **Total lint time**: ~1.6 seconds (Python + C++ + JavaScript)
