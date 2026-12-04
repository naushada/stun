#!/bin/sh
# Compile everything with warnings as errors, then run each *Test class.
set -e
cd "$(dirname "$0")"
out=$(mktemp -d)
fx="--module-path $JAVAFX_LIB --add-modules javafx.controls"
javac $fx -Xlint:all -Werror -d "$out" $(find src test -name '*.java')
cp src/softphone/softphone.css "$out/softphone/"
for t in $(cd test && find . -name '*Test.java' | sed 's|^\./||; s|\.java$||; s|/|.|g'); do
    # a virtual X display, for the tests that open a window
    timeout 90 xvfb-run -a java -ea $fx --enable-native-access=javafx.graphics \
        -Dprism.order=sw -cp "$out" "$t"
done
