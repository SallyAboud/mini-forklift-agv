#!/usr/bin/env bash
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
cp -r backend/{web,app,run.py,AGV_Camera.ino} "$tmp/"
python -c 'import pathlib,sys;p=pathlib.Path(sys.argv[1]);p.write_text(p.read_text().replace(":8000",":37812"))' "$tmp/run.py"
(cd "$tmp" && exec python -c 'import run;run.uvicorn.run(run.Laptop(),host="127.0.0.1",port=37812)') >"$tmp/test.log" 2>&1 &
pid=$!
trap 'kill "$pid" 2>/dev/null || true' EXIT
for i in {1..60}; do if grep -q 'Uvicorn running' "$tmp/test.log"; then break; fi; sleep .3; done
kill -0 "$pid"
python tests/ui.py "$tmp"
