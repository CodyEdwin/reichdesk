#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
for script in bin/reichdesk bin/reich-shell bin/reich-desktop bin/reich-settings \
              bin/reich-launch bin/reich-bg; do
    sh -n "$script" 2>/dev/null || python3 -c "import ast,sys; ast.parse(open(sys.argv[1]).read())" "$script"
done
python3 tests/desktop_model_test.py
python3 tests/layer_shell_test.py
python3 -m py_compile display/tests/native_client.py     bin/reich-start bin/reich-launch lib/reich_apps.py     lib/reich_start_menu.py lib/reich_ui.py
make -C display >/dev/null
echo "reichdesk tests: ok"
