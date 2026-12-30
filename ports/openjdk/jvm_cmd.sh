#!/bin/sh
# Builds a command written in Java, Kotlin or Scala (userspace/cmd/
# <name>.java, <name>.kt, <name>.scala, or a folder of them) into
# /bin/<name>.jar, which KOS's loader runs as `/bin/java -jar
# /bin/<name>.jar <args>` (make openjdk).
#
#   jvm_cmd.sh <out.jar> <java|kotlin|scala> <source>...
#
# The main class is the one with `public static void main(String[])`:
# Java's; for Kotlin, the class a file's top-level `fun main` is in
# (<File>Kt); for Scala, an `@main` method's or an object's with `def
# main(args: Array[String])`. Exactly one class must have it. A Kotlin
# or Scala command's jar names its language's runtime in its Class-Path:
# /.kos/lib/kotlin/kotlin-stdlib.jar or /.kos/lib/scala/scala-library.jar,
# which make disk puts there once, for every command in that language.
#
# Compiled with this computer's JDK (JDK_HOME, or Homebrew's openjdk),
# which must be KOS's release, and its kotlinc (KOTLINC) or scalac
# (SCALAC). Every JDK module it uses must be in KOS's /jdk (checked with
# jdeps against build/openjdk/disk/jdk/release).
set -e

OUT=$1
KIND=$2
shift 2

JDK_VSN=27
HOST_JDK=${JDK_HOME:-/opt/homebrew/opt/openjdk/libexec/openjdk.jdk/Contents/Home}
KOTLINC=${KOTLINC:-kotlinc}
KOTLIN_RUNTIME=/.kos/lib/kotlin/kotlin-stdlib.jar
SCALAC=${SCALAC:-scalac}
SCALA_RUNTIME=/.kos/lib/scala/scala-library.jar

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
    scala)
        JAVA_HOME=$HOST_JDK "$SCALAC" -java-output-version "$JDK_VSN" -color:never -d "$TMP/classes" "$@"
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

# It's compiled against this computer's whole JDK, but KOS's /jdk has only
# some of its modules (build.sh's MODULES): a command using another one
# would build fine and then fail on KOS with NoClassDefFoundError. jdeps
# says which modules the classes use (its language's runtime isn't here,
# hence --ignore-missing-deps); each must be in /jdk, once it's built.
KOS_RELEASE=${KOS_JDK_RELEASE:-$(cd "$(dirname "$0")/../.." && pwd)/build/openjdk/disk/jdk/release}
if [ -f "$KOS_RELEASE" ]; then
    HAVE=$(sed -n 's/^MODULES="\(.*\)"$/\1/p' "$KOS_RELEASE")
    NEED=$("$HOST_JDK/bin/jdeps" --multi-release "$JDK_VSN" --ignore-missing-deps --print-module-deps "$TMP/classes" | tr , ' ')
    for m in $NEED; do
        case " $HAVE " in
            *" $m "*) ;;
            *) die "$OUT uses the module $m, which KOS's /jdk doesn't have: add it to MODULES in ports/openjdk/build.sh and run make openjdk" ;;
        esac
    done
fi

{
    echo "Main-Class: $MAIN"
    [ "$KIND" = kotlin ] && echo "Class-Path: file:$KOTLIN_RUNTIME"
    [ "$KIND" = scala ] && echo "Class-Path: file:$SCALA_RUNTIME"
    echo "Created-By: KOS (ports/openjdk/jvm_cmd.sh)"
} > "$TMP/manifest"
rm -f "$OUT"
"$HOST_JDK/bin/jar" --create --file "$OUT" --manifest "$TMP/manifest" -C "$TMP/classes" .
