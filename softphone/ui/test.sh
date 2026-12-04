#!/bin/sh
# Compile everything with warnings as errors, then run each *Test class.
set -e
cd "$(dirname "$0")"
out=$(mktemp -d)
javac -Xlint:all -Werror -d "$out" $(find src test -name '*.java')
for t in $(cd test && find . -name '*Test.java' | sed 's|^\./||; s|\.java$||; s|/|.|g'); do
    timeout 60 java -ea -cp "$out" "$t"
done
