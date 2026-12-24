#!/bin/sh
out=$("$@" 2>&1)
code=$?
if [ $code -ne 0 ]; then
  printf '%s\n' "$out" | grep -E 'error:|undefined|Undefined|ld:|fatal' | head -c 5000 | while IFS= read -r line; do
    esc=$(printf '%s' "$line" | sed 's/%/%25/g; s/\r/%0D/g')
    echo "::error title=compiler::$esc"
  done
fi
printf '%s\n' "$out"
exit $code


