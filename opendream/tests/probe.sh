#!/bin/bash
# probe.sh <opendream checkout> <work dir> [loss]: robust/ by itself joins an unmodified OpenDream server in world/od.dm.
# The checkout must be built, as for odtest.sh, and so is what BUILD=<folder> is for. Needs .NET 10 for the server only.
[[ -n $2 ]] || { echo "usage: probe.sh <opendream checkout> <work dir> [loss]" >&2; exit 2; }
od=$(realpath "$1"); mkdir -p "$2"; work=$(realpath "$2"); here=$(dirname "$(realpath "$0")")
export HOME=$work/home XDG_DATA_HOME=$work/share; mkdir -p "$HOME" "$XDG_DATA_HOME" "$work/world"
build=${BUILD:-$work}; mkdir -p "$build"; exec 9>"$build/lock"; flock 9
{ cmake -S "$here/.." -B "$build/opendream" -G Ninja && ninja -C "$build/opendream" -j3 robust_probe; } >"$build/opendream.log" 2>&1 ||
    { tail -20 "$build/opendream.log"; exit 1; }
flock -u 9; exec 9>&-
cp "$here"/world/* "$work/world/"
printf '#include "od.dm"\n' >"$work/world/od.dme"
dotnet "$od/bin/DMCompiler/DMCompiler.dll" "$work/world/od.dme" >"$work/compile.log" 2>&1 || { cat "$work/compile.log"; exit 1; }
port=$((25000 + $$ % 1000 * 3))
cd "$od/bin" || exit 1
timeout -k 2 90 Content.Server/OpenDreamServer --cvar opendream.json_path="$work/world/od.json" --cvar net.port=$port \
    --cvar net.bindto=127.0.0.1 --cvar status.bind=127.0.0.1:$port --cvar opendream.topic_port=$((port + 2)) \
    --data-dir "$work/srv" >"$work/server.log" 2>&1 & server=$!
trap 'kill $server 2>/dev/null' EXIT; trap "exit 143" INT TERM
for _ in $(seq 300); do grep -q -- '-> Ready' "$work/server.log" && break; kill -0 $server 2>/dev/null || break; sleep .1; done
hash=$(grep -o 'Serializer Types Hash: [0-9A-F]*' "$work/server.log" | head -1 | cut -d' ' -f4)
timeout 60 "$build/opendream/tests/robust_probe" Content.Server $port "$hash" $3; rc=$?
kill $server 2>/dev/null; wait $server 2>/dev/null
grep -hE '\[(WARN|ERRO|FATL)\]|Unhandled' "$work/server.log" | sort | uniq -c | head
exit $rc
