#!/bin/sh
# Builds a KOS command from Gleam sources (make disk runs this for each
# userspace/cmd/<name>.gleam, or a folder's .gleam files, on this computer):
#
#   ports/otp/gleam_cmd.sh OUT SOURCE...
#
# makes a Gleam project of them (ports/otp/gleam: its gleam.toml and pinned
# manifest.toml, with the sources in src/), builds it for Erlang, and has
# ports/otp/pack_beams.escript write the modules the command uses, as BEAM
# bytecode, to OUT (<name>.beams), the same as an Elixir command's. One
# module must have `pub fn main(args: List(String))`; if it returns an Int,
# that's the exit status. KOS runs it with /otp/lib/kos_cmd, like Elixir.
set -e
GLEAM=${GLEAM:-gleam}
PORT=$(cd "$(dirname "$0")" && pwd)
OUT=$1; shift
SRCDIR=$(dirname "$1")

TMP=$(cd "$(mktemp -d "${TMPDIR:-/tmp}/kos_gleam.XXXXXX")" && pwd -P)
trap 'rm -rf "$TMP"' EXIT
cp "$PORT/gleam/gleam.toml" "$PORT/gleam/manifest.toml" "$TMP/"
mkdir "$TMP/src"
for f in "$@"; do cp "$f" "$TMP/src/"; done

# Gleam names files by their place in the project: say where they really
# are. Its progress lines are left out; warnings and errors are shown.
show() {
	sed "s|$TMP/src/|$SRCDIR/|g" "$TMP/log" |
		grep -Ev '^ *(Compiling|Compiled|Downloaded|Downloading|Resolving|Added) ' >&2 || true
}
if ! (cd "$TMP" && "$GLEAM" build --target erlang) >"$TMP/log" 2>&1; then
	show; exit 1
fi
show
escript "$PORT/pack_beams.escript" "$OUT" "$TMP/build/dev/erlang/kos_cmd/ebin" "$TMP/build/dev/erlang"/*/ebin
