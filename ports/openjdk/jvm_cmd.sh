#!/bin/sh
# Builds a command written in Java or Kotlin (userspace/cmd/<name>.java,
# <name>.kt, or a folder of them) into /bin/<name>.jar, which KOS's loader
# runs as `/bin/java -jar /bin/<name>.jar <args>` (make openjdk).
#
#   jvm_cmd.sh <out.jar> <java|kotlin> <source>...
#
# The main class is the one with `public static void main(String[])`:
# Java's, or for Kotlin, the class a file's top-level `fun main` is in
# (<File>Kt). Exactly one class must have it. A Kotlin command's jar
# names Kotlin's runtime, /.kos/lib/kotlin/kotlin-stdlib.jar (which make
# disk puts there once, for every Kotlin command), in its Class-Path.
#
# Compiled with this computer's JDK (JDK_HOME, or Homebrew's openjdk),
# which must be KOS's release, and for Kotlin, its kotlinc (KOTLINC).
set -e

OUT=$1
KIND=$2
shift 2

JDK_VSN=27
HOST_JDK=${JDK_HOME:-/opt/homebrew/opt/openjdk/libexec/openjdk.jdk/Contents/Home}
KOTLINC=${KOTLINC:-kotlinc}
KOTLIN_RUNTIME=/.kos/lib/kotlin/kotlin-stdlib.jar

die() { printf 'jvm_cmd: %s\n' "$*" >&2; exit 1; }

TMP=$(mktemp -d "${TMPDIR:-/tmp}/kos-jvm-cmd.XXXXXX")
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/classes"

case $KIND in
    java)
        "$HOST_JDK/bin/javac" --release "$JDK_VSN" -encoding UTF-8 -d "$TMP/classes" "$@"
        ;;
    kotlin)
        # Quietly: kotlinc chats about its JDK on stderr.
        "$KOTLINC" -jvm-target "$JDK_VSN" -jdk-home "$HOST_JDK" -nowarn -d "$TMP/classes" "$@" 2>"$TMP/kotlinc.log" \
            || { cat "$TMP/kotlinc.log" >&2; exit 1; }
        ;;
    *) die "unknown language $KIND" ;;
esac

# The class with main.
MAIN=
for f in $(cd "$TMP/classes" && find . -name '*.class' ! -name '*$*' | sed 's|^\./||; s|\.class$||'); do
    class=$(echo "$f" | tr / .)
    if "$HOST_JDK/bin/javap" -public -cp "$TMP/classes" "$class" 2>/dev/null \
        | grep -Eq 'public static (final )?void main\(java.lang.String\[\]\)'; then
        [ -z "$MAIN" ] || die "$OUT: both $MAIN and $class have main"
        MAIN=$class
    fi
done
[ -n "$MAIN" ] || die "$OUT: no class has public static void main(String[])"

{
    echo "Main-Class: $MAIN"
    [ "$KIND" = kotlin ] && echo "Class-Path: file:$KOTLIN_RUNTIME"
    echo "Created-By: KOS (ports/openjdk/jvm_cmd.sh)"
} > "$TMP/manifest"
rm -f "$OUT"
"$HOST_JDK/bin/jar" --create --file "$OUT" --manifest "$TMP/manifest" -C "$TMP/classes" .
