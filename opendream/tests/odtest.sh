#!/bin/bash
# odtest.sh <opendream checkout> <work dir>: a player of Fugue (play.h) joins an unmodified OpenDream server through the bridge
# and plays in world/od.dm. The checkout must be built: DMCompiler, OpenDreamServer and OpenDreamClient, in Release.
# Needs .NET 10. In the environment:
#   OPENDREAM=<command>   the bridge to test, `<fugue-qt> opendream` for one; without it fugue_opendream is built here
#   BUILD=<folder>        for what is built here; runs that share one build only once
#   ACCOUNT=1             the server lets no guests in, and the player signs in at accounts.py
#   OTHER=<checkout>      after the play, the server is replaced by this one on the same port, and Fugue joins it again
#   SHOW=<seconds>        the servers stay up that long
[[ -n $2 ]] || { echo "usage: odtest.sh <opendream checkout> <work dir>" >&2; exit 2; }
od=$(realpath "$1"); mkdir -p "$2"; work=$(realpath "$2"); here=$(dirname "$(realpath "$0")")
unset DISPLAY WAYLAND_DISPLAY DBUS_SESSION_BUS_ADDRESS
export HOME=$work/home XDG_DATA_HOME=$work/share; mkdir -p "$HOME" "$XDG_DATA_HOME" "$work/world" "$work/fugue"
build=${BUILD:-$work}; mkdir -p "$build"; exec 9>"$build/lock"; flock 9
bridge=($OPENDREAM); need=(odtest)
[[ $OPENDREAM ]] || { bridge=("$build/opendream/fugue_opendream"); need+=(fugue_opendream); }
{ cmake -S "$here/.." -B "$build/opendream" -G Ninja && ninja -C "$build/opendream" -j3 "${need[@]}"; } >"$build/opendream.log" 2>&1 ||
    { tail -20 "$build/opendream.log"; exit 1; }
cp "$build/opendream/tests/odtest" "$work/odtest"
cp "$here"/world/* "$work/world/"; echo "keep these" >"$work/world/notes.txt"
printf '#include "od.dm"\n' >"$work/world/od.dme"
dotnet "$od/bin/DMCompiler/DMCompiler.dll" "$work/world/od.dme" >"$work/compile.log" 2>&1 || { cat "$work/compile.log"; exit 1; }
flock -u 9; exec 9>&-
port=$((21000 + $$ % 1000 * 3)); limit=$((60 + ${SHOW:-0} ${OTHER:+ + 60}))
until_log() { for _ in $(seq 300); do grep -q -- "$1" "$2" 2>/dev/null && return; kill -0 "$3" 2>/dev/null || return 1; sleep .1; done; return 1; }
pids=(); trap 'kill "${pids[@]}" 2>/dev/null' EXIT; trap "exit 143" INT TERM
accounts=()
if [[ $ACCOUNT ]]; then
    service=http://127.0.0.1:$((port + 4000))
    accounts=(--cvar net.max_rapid_connections=100 --cvar auth.mode=1 --cvar auth.allowlocal=false --cvar "auth.server=$service/")
    python3 "$here/accounts.py" $((port + 4000)) >"$work/accounts.log" 2>&1 & service_pid=$!
    trap 'kill "${pids[@]}" $service_pid 2>/dev/null' EXIT
    for _ in $(seq 50); do (exec 3<>/dev/tcp/127.0.0.1/$((port + 4000))) 2>/dev/null && break; sleep .1; done
    must() { local want=$1 text=$2 got; shift 2; got=$("${bridge[@]}" "$@" 2>&1); local rc=$?
        if [[ $rc == "$want" && $got == *"$text"* ]]; then echo "ok   sign-in: $text"; else echo "FAIL sign-in: $text: $rc $got"; exit 1; fi; }
    sign=(sign-in --files "$work/files" --account-service "$service")
    must 1 "Invalid login credentials" "${sign[@]}" --user fugue <<<"wrong"
    must 11 "needs a two-factor code" "${sign[@]}" --user careful <<<"not a real one"
    must 12 "code is wrong or too old" "${sign[@]}" --user careful --code 000000 <<<"not a real one"
    must 2 "usage: " "${sign[@]}" --user --code 1 </dev/null
    must 1 "has to be reached over https" sign-in --files "$work/files" --account-service http://192.0.2.1 --user fugue <<<"x"
    openssl req -x509 -newkey rsa:2048 -nodes -days 2 -subj /CN=localhost -addext subjectAltName=DNS:localhost \
        -keyout "$work/key.pem" -out "$work/cert.pem" 2>/dev/null; cat "$work/key.pem" >>"$work/cert.pem"
    python3 "$here/accounts.py" $((port + 4001)) "$work/cert.pem" >"$work/https.log" 2>&1 & https_pid=$!
    trap 'kill "${pids[@]}" $service_pid $https_pid 2>/dev/null' EXIT
    for _ in $(seq 50); do (exec 3<>/dev/tcp/127.0.0.1/$((port + 4001))) 2>/dev/null && break; sleep .1; done
    https=(sign-in --files "$work/files" --user fugue --account-service)
    must 1 "certificate is not good" "${https[@]}" https://localhost:$((port + 4001)) <<<"not a real one"
    export SSL_CERT_FILE=$work/cert.pem
    must 1 "certificate is not good" "${https[@]}" https://127.0.0.1:$((port + 4001)) <<<"not a real one"
    must 0 "Signed in as fugue" "${https[@]}" https://localhost:$((port + 4001)) <<<"not a real one"
    unset SSL_CERT_FILE
    grep -q authenticate "$work/https.log" && [[ $(grep -c POST "$work/https.log") == 1 ]] ||
        { echo "FAIL a password went to a server that was not checked"; exit 1; }
    must 0 "Signed in as careful" "${sign[@]}" --user careful --code 123456 <<<"not a real one"
    must 0 "" sign-out --files "$work/files"
    [[ ! -e $work/files/ss14-account ]] || { echo "FAIL signing out left the account"; exit 1; }
    must 0 "Signed in as fugue" "${sign[@]}" --user fugue <<<"not a real one"
    [[ $(stat -c %a "$work/files/ss14-account") == 600 ]] || { echo "FAIL others can read the account"; exit 1; }
fi
cd "$od/bin" || exit 1
# vg's fork sends the turfs in a vis_contents
grep -qa VisTurfs Content.Server/OpenDreamShared.dll && export VIS_TURFS=1
serve() { exec timeout -k 2 $limit Content.Server/OpenDreamServer --cvar opendream.json_path="$1/od.json" --cvar net.port=$port \
    --cvar net.bindto=127.0.0.1 --cvar status.bind=127.0.0.1:$port --cvar opendream.topic_port=$((port + 2)) "${accounts[@]}" \
    --data-dir "$2" >"$3" 2>&1; }
serve "$work/world" "$work/srv" "$work/od.log" & pids+=($!)
how=(--libraries Content.Server --server-port $port)
# With its client built, the server hands out its library, and the bridge needs only the address.
[[ -e Content.Client/OpenDreamShared.dll ]] && { how=(--join ss14://127.0.0.1:$port); until_log '-> Ready' "$work/od.log" "${pids[0]}"; }
joins=("${bridge[@]}" "${how[@]}" --files "$work/files" --port $((port + 1)))
timeout -k 2 $limit $WRAP "${joins[@]}" >"$work/bridge.log" 2>&1 & pids+=($!)
until_log '-> Ready' "$work/od.log" "${pids[0]}" && until_log 'Fugue may join' "$work/bridge.log" "${pids[1]}" &&
    ${PLAY:-timeout 60 "$work/odtest"} $((port + 1)) "$work/fugue"; rc=$?
if [[ $ACCOUNT ]]; then  # those the server does not let in are told why
    refused() { "${bridge[@]}" --libraries Content.Server --files "$2" --server-port $port --port $((port + 4002)) >"$work/refused.log" 2>&1 & local b=$!
        until_log 'Fugue may join' "$work/refused.log" $b; timeout 20 "$work/odtest" $((port + 4002)) "$work/fugue" >"$work/refused.out" 2>&1
        kill $b; wait $b 2>/dev/null
        if grep -q "chat The server ended the connection: .*$1" "$work/refused.out"; then echo "ok   refused: $1"
        else echo "FAIL refused: $1"; tail -n 3 "$work/refused.out" "$work/refused.log"; rc=1; fi; }
    refused "requires authentication" "$work/nobody"
    mkdir -p "$work/ended"; { head -3 "$work/files/ss14-account"; echo 2999-01-01T00:00:00Z; echo revoked; } >"$work/ended/ss14-account"
    refused "sign-in has ended" "$work/ended"
fi
if [[ $OTHER ]]; then
    other=$(realpath "$OTHER"); mkdir -p "$work/other"; cp "$here"/world/* "$work/world/od.dme" "$work/other/"
    dotnet "$other/bin/DMCompiler/DMCompiler.dll" "$work/other/od.dme" >"$work/other/compile.log" 2>&1 || rc=1
    kill "${pids[0]}"; wait "${pids[0]}" 2>/dev/null
    timeout 20 "$work/odtest" $((port + 1)) "$work/fugue" >"$work/nobody.out" 2>&1
    if grep -q "chat The server cannot be joined: cannot reach" "$work/nobody.out"; then echo "ok   nobody there"
    else echo "FAIL nobody there"; tail -n 3 "$work/nobody.out"; rc=1; fi
    cd "$other/bin" && { serve "$work/other" "$work/other/srv" "$work/other/od.log" & pids[0]=$!; }; cd "$od/bin" || exit 1
    until_log '-> Ready' "$work/other/od.log" "${pids[0]}"
    timeout 40 "$work/odtest" $((port + 1)) "$work/fugue" again || { rc=1; tail -3 "$work/other/od.log"; }
fi
if [[ $ACCOUNT ]]; then  # after the other server, as it signs the account out
    if [[ ! $BRIDGE && -e Content.Client/OpenDreamShared.dll ]]; then  # started as Fugue's launcher does, with a game
        mkdir -p "$work/new"; cp "$work/files/ss14-account" "$work/new/"
        ends() { local want=$1 text=$2 files=$3 got; got=$(timeout 60 "${bridge[@]}" --join ss14://127.0.0.1:$port --files "$files" \
                --port $((port + 4003)) -- "${@:4}" 2>&1); local rc=$?
            if [[ $rc == "$want" && $got == *"$text"* ]]; then echo "ok   ends with $want: $text"
            else echo "FAIL ends with $want: $text: $rc $got"; return 1; fi; }
        bridge=(env --default-signal=PIPE "${bridge[@]}")  # as the launcher starts it
        plays=(timeout 30 "$work/odtest" $((port + 4003)) "$work/fugue")
        for code in 0 10 13; do ends $((code > 0)) "Fugue may join" "$work/files" sh -c "exit $code" || rc=1; done
        ends 0 "SIGPIPE ends the game" "$work/files" bash -c '
            n=$(sed -n "s/^SigIgn:[[:space:]]*//p" /proc/self/status); (( 0x$n & 0x1000 )) || echo SIGPIPE ends the game' || rc=1
        ROBUST_AUTH_TOKEN=handed-over ends 0 "no token for the game" "$work/nobody" \
            sh -c 'env | grep ^ROBUST_AUTH || echo no token for the game' || rc=1
        python3 - "$work/files/ss14-account" "$service" <<'EOF'
import json, sys, urllib.request
token = open(sys.argv[1]).read().split("\n")[4]
urllib.request.urlopen(urllib.request.Request(sys.argv[2] + "/api/auth/logout", json.dumps({"token": token}).encode()))
EOF
        ends 13 "replaced by a newer one" "$work/new" sh -c "sed -i 5s/.*/another/ '$work/new/ss14-account'; exec ${plays[*]}" || rc=1
        [[ $(sed -n '4,5p' "$work/new/ss14-account") == 20*-*another ]] && ! grep -q "$(date -u +%F)" "$work/new/ss14-account" ||
            { echo "FAIL a new sign-in was marked as ended"; rc=1; }
        ends 13 "sign-in has ended" "$work/files" "${plays[@]}" || rc=1
        [[ $(sed -n 4p "$work/files/ss14-account") == $(date -u +%F)T* ]] || { echo "FAIL the ended sign-in is not remembered"; rc=1; }
    fi
fi
[[ $SHOW ]] && { echo "Fugue may join 127.0.0.1:$((port + 1))"; sleep "$SHOW" & pids+=($!); wait $!; }
if [[ $ACCOUNT ]]; then
    if grep -q 'with username "\?fugue"\? user ID "\?8f2c1f8e-3b1d-4c55-9a77-0123456789ab' "$work/od.log"; then echo "ok   the server knows the account"
    else echo "FAIL the server does not know the account"; grep Approved "$work/od.log"; rc=1; fi
fi
echo "bridge log:"; tail -n 50 "$work/bridge.log"
kill "${pids[@]}" 2>/dev/null; wait "${pids[@]}" 2>/dev/null
grep -hE '\[(ERRO|FATL)\]|Unhandled' "$work/od.log" "$work/bridge.log" | sort | uniq -c | head
exit $rc
