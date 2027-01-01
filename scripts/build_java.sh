#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
VERSION="$(tr -d '[:space:]' < "$ROOT/VERSION")"
ARCH_FLAGS="${ARCH_FLAGS:--march=native}"

JAVA_HOME_DIR="${JAVA_HOME:-$(dirname "$(dirname "$(readlink -f "$(command -v javac)")")")}"
OUT_DIR="$ROOT/build/java"
CLASSES_DIR="$OUT_DIR/classes"
TEST_CLASSES_DIR="$OUT_DIR/test-classes"
NATIVE_STAGE="$CLASSES_DIR/META-INF/native/linux-x86_64"

rm -rf "$OUT_DIR"
mkdir -p "$CLASSES_DIR" "$TEST_CLASSES_DIR" "$NATIVE_STAGE"

echo "[Java] Building JNI native library (ARCH_FLAGS=$ARCH_FLAGS)..."
g++ -std=c++20 -O3 $ARCH_FLAGS -DNDEBUG -Wall -Wextra -fPIC -shared -pthread \
    -I"$ROOT/include" \
    -I"$JAVA_HOME_DIR/include" \
    -I"$JAVA_HOME_DIR/include/linux" \
    "$ROOT/java/native/apex_search_jni.cpp" \
    -o "$NATIVE_STAGE/libapex_search_jni.so"

echo "[Java] Compiling Java 11 library sources..."
javac --release 11 -encoding UTF-8 -d "$CLASSES_DIR" \
    "$ROOT"/java/src/main/java/io/minaryhub/apexsearch/*.java

cp "$ROOT/LICENSE" "$CLASSES_DIR/META-INF/LICENSE.txt"

cat > "$OUT_DIR/MANIFEST.MF" <<EOF
Manifest-Version: 1.0
Implementation-Title: APEX-Search for Java
Implementation-Version: $VERSION
Implementation-Vendor: MinaryHub
Main-Class: io.minaryhub.apexsearch.ApexDemoCli
EOF

JAR_PATH="$OUT_DIR/apex-search-$VERSION.jar"
SRC_JAR="$OUT_DIR/apex-search-$VERSION-sources.jar"
jar cfm "$JAR_PATH" "$OUT_DIR/MANIFEST.MF" -C "$CLASSES_DIR" .
jar cf "$SRC_JAR" -C "$ROOT/java/src/main/java" .

echo "[Java] Running JNI + Pure Java parity test suite..."
javac --release 11 -encoding UTF-8 -cp "$JAR_PATH" -d "$TEST_CLASSES_DIR" \
    "$ROOT/java/src/test/java/io/minaryhub/apexsearch/ApexSearchTest.java" \
    "$ROOT/java/examples/JavaQuickstart.java"

java -cp "$JAR_PATH:$TEST_CLASSES_DIR" io.minaryhub.apexsearch.ApexSearchTest
java -cp "$JAR_PATH:$TEST_CLASSES_DIR" JavaQuickstart
java -jar "$JAR_PATH"

echo "[Java] Built $JAR_PATH ($(stat -c%s "$JAR_PATH") bytes)"
