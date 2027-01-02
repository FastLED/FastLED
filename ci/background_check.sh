# Shell of the background steps in template_unit_test.yml: bash, plus a file
# that exists while the step runs. A wait step cannot have a condition, so small
# runners look for these files to let the checks finish before the native build.
mkdir -p "$RUNNER_TEMP/checks"
running="$RUNNER_TEMP/checks/$$"
: > "$running"
trap 'rm -f "$running"' EXIT
bash --noprofile --norc -eo pipefail "$1"
