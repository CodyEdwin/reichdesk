#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
for script in bin/reichdesk bin/reich-shell bin/reich-desktop bin/reich-settings \
              bin/reich-launch bin/reich-bg; do
    sh -n "$script" 2>/dev/null || python3 -c "import ast,sys; ast.parse(open(sys.argv[1]).read())" "$script"
done
python3 tests/desktop_model_test.py
echo "reichdesk tests: ok"
