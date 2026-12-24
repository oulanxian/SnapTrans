#!/bin/sh
# Filter -framework AGL (removed in macOS 26 SDK, Qt 6.8 still references it)
n=$#
i=0
while [ $i -lt $n ]; do
  a=$1; shift
  if [ "$a" = "-framework" ] && [ "$1" = "AGL" ]; then shift; i=$((i+2)); continue; fi
  case "$a" in *-framework,AGL*|*AGL.framework*) i=$((i+1)); continue;; esac
  set -- "$@" "$a"
  i=$((i+1))
done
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
