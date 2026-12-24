#!/bin/sh
# CI diagnostic: surface compiler errors as GitHub annotations so they are
# visible without log access (macOS build failures were opaque).
out=$("$@" 2>&1)
code=$?
if [ $code -ne 0 ]; then
  printf '%s\n' "$out" | head -c 6000 | while IFS= read -r line; do
    esc=$(printf '%s' "$line" | sed 's/%/%25/g; s/\r/%0D/g')
    echo "::error title=compiler::$esc"
  done
fi
printf '%s\n' "$out"
exit $code
