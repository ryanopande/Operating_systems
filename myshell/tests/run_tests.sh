#!/bin/sh
# run_tests.sh: automated checks for the Phase 1 fixes, the Phase 3 client/server
# behaviour and the Phase 4 scheduler. run from the project directory after "make":
#     sh tests/run_tests.sh
# the scheduler tests run real programs, so the whole script takes about 4 minutes.
# on a shared machine pick a free port:  PORT=24800 sh tests/run_tests.sh

ROOT=$(pwd)
WORK=$(mktemp -d)
PORT=${PORT:-9300}
PASS=0
FAIL=0

# check <description> <expected text> <actual text>
check() {
    if [ "$2" = "$3" ]; then
        PASS=$((PASS + 1)); echo "PASS  $1"
    else
        FAIL=$((FAIL + 1)); echo "FAIL  $1"; echo "  expected: $2"; echo "  actual:   $3"
    fi
}

cd "$WORK" || exit 1
printf 'beta\nalpha beta\nalpha\nbeta\n' > input.txt

# ---- Phase 1 feedback fixes ----
echo OLD > out.txt
"$ROOT/myshell" > /dev/null <<'SH'
echo A > first.txt > out.txt
exit
SH
check "echo A > first.txt > out.txt creates first.txt" "yes" "$([ -f first.txt ] && echo yes)"
check "first.txt is empty"                              "0"   "$(wc -c < first.txt | tr -d ' ')"
check "out.txt holds the output"                        "A"   "$(cat out.txt)"

out=$("$ROOT/myshell" 2>&1 <<'SH'
cat < missing.txt < input.txt
exit
SH
)
check "cat < missing.txt < input.txt reports missing.txt only" "$(printf '$ File not found.\n$ ')" "$out"

echo OLDERR > err.txt
out=$("$ROOT/myshell" 2>&1 <<'SH'
cat 2> err.txt < missing.txt
exit
SH
)
check "cat 2> err.txt < missing.txt prints nothing"  '$ $ ' "$out"
check "err.txt now holds the missing-file error"     "File not found." "$(cat err.txt)"

rm -f first.txt
out=$("$ROOT/myshell" 2>&1 <<'SH'
cat > first.txt < missing.txt
exit
SH
)
check "cat > first.txt < missing.txt reports the error" "$(printf '$ File not found.\n$ ')" "$out"
check "...but still creates first.txt first"            "yes" "$([ -f first.txt ] && echo yes)"

# ---- helpers for the client/server tests ----
mkdir -p tests
ln -s "$ROOT/demo" demo
ln -s "$ROOT/tests/hello" tests/hello

alive() { kill -0 "$1" 2>/dev/null && echo yes || echo no; }

# a fresh server for each group, so client numbers always start at 1
start_server() { # <log file>
    "$ROOT/server" $PORT > "$1" 2>&1 &
    SERVER_PID=$!
    # wait for the banner: the first launch of a new binary can be slow
    tries=0
    until grep -q 'Server Started' "$1" 2>/dev/null || [ $tries -ge 50 ]; do
        sleep 0.1; tries=$((tries + 1))
    done
}
stop_server() { kill $SERVER_PID 2>/dev/null; wait $SERVER_PID 2>/dev/null; }

# connect now, send the commands after <delay> seconds. sets CPID to the client
client_bg() { # <delay> <log file> <printf string>
    ( sleep "$1"; printf "$3" ) | "$ROOT/client" 127.0.0.1 $PORT > "$2" 2>&1 &
    CPID=$!
    sleep 0.2
}

has()    { grep -q -- "$1" "$2" && echo yes || echo no; }
count()  { grep -c -- "$1" "$2"; }
line_of() { grep -n -- "$1" "$2" | head -n 1 | cut -d: -f1; }
before() { # <first pattern> <second pattern> <file>
    a=$(line_of "$1" "$3"); b=$(line_of "$2" "$3")
    [ -n "$a" ] && [ -n "$b" ] && [ "$a" -lt "$b" ] && echo yes || echo no
}
summary() { grep '^(0)-' "$1" | tail -n 1; }
order()   { summary "$1" | sed 's/-([0-9]*)//g; s/^(0)-//'; }
# every time in the summary within 1 second of the expected one
times_near() { # <log> <expected times>
    summary "$1" | grep -o '([0-9]*)' | tr -d '()' | tr '\n' ' ' | awk -v want="$2" '
        { n = split(want, w, " "); ok = (NF == n)
          for (i = 1; i <= n; i++) { d = $i - w[i]; if (d < -1 || d > 1) ok = 0 }
          print ok ? "yes" : "no" }'
}
# the demo lines a client received must be exactly 0/N .. N/N, once each, in order
demo_ok() { # <client log> <N>
    want=$(i=0; while [ $i -le $2 ]; do echo "Demo $i/$2"; i=$((i + 1)); done)
    got=$(grep -o 'Demo [0-9]*/[0-9]*' "$1")
    [ "$want" = "$got" ] && echo yes || echo no
}
# only this user's processes: on a shared server other people may run ./demo too
procs() { ps -u "$(id -u)" -o args | grep -c "demo $1\$"; }

# ---- demo program on its own ----
echo; echo "== demo program"
START=$(date +%s)
./demo 3 > demo.log
ELAPSED=$(( $(date +%s) - START ))
check "demo 3 prints 0/3 to 3/3"     "yes" "$(demo_ok demo.log 3)"
check "demo 3 takes about 3 seconds" "yes" "$([ $ELAPSED -ge 2 ] && [ $ELAPSED -le 4 ] && echo yes)"
./demo > /dev/null; check "demo without N fails" "1" "$?"
check "demo rejects text"     "ERROR: N must be a number from 1 to 86400" "$(./demo abc)"
check "demo rejects zero"     "ERROR: N must be a number from 1 to 86400" "$(./demo 0)"
check "demo rejects negative" "ERROR: N must be a number from 1 to 86400" "$(./demo -4)"

# ---- Phase 1-3 behaviour through the server ----
echo; echo "== shell commands through the server (Phases 1-3)"
start_server server.log
printf 'echo hello\nunknowncmd\ncat < input.txt | sort | head -n 1\necho x1 > f.txt\ncat f.txt\nls |\necho "a | b"\nexit\n' \
    | "$ROOT/client" 127.0.0.1 $PORT > client.log 2>&1
sleep 0.5
check "client shows the banner"          "yes" "$(has '^Connected to a server$' client.log)"
check "client shows command output"      "yes" "$(has '^>>> hello$' client.log)"
check "client shows not-found message"   "yes" "$(has 'Command not found: unknowncmd' client.log)"
check "pipes and input redirection work" "yes" "$(has '>>> alpha$' client.log)"
check "output redirection works"         "yes" "$(has '>>> x1$' client.log)"
check "syntax error reaches the client"  "yes" "$(has 'Command missing after pipe\|missing' client.log)"
check "quoted pipe stays text"           "yes" "$(has 'a | b' client.log)"
check "client prints Disconnected"       "yes" "$(has 'Disconnected from server\.' client.log)"
check "log has an [ERROR] for unknowncmd" "yes" "$(has '^\[ERROR\] \[Client #1 - 127\.0\.0\.1:[0-9]*\] Command not found: "unknowncmd"$' server.log)"
check "log has an [ERROR] for bad syntax" "yes" "$(has '^\[ERROR\] \[Client #1 - 127\.0\.0\.1:[0-9]*\] Command missing after pipe' server.log)"
check "log has the banner"               "yes" "$(has '| Hello, Server Started |' server.log)"
check "log has the connection"           "yes" "$(has '^\[1\]<<< client connected$' server.log)"
check "log has the command"              "yes" "$(has '^\[1\]>>> echo hello$' server.log)"
check "log has created (-1)"             "yes" "$(has '^(1)--- created (-1)$' server.log)"
check "log has started (-1)"             "yes" "$(has '^(1)--- started (-1)$' server.log)"
check "log has bytes sent"               "yes" "$(has '^\[1\]<<< 6 bytes sent$' server.log)"
check "log has ended (-1)"               "yes" "$(has '^(1)--- ended (-1)$' server.log)"
check "log has the disconnect"           "yes" "$(has '^\[1\]<<< client disconnected$' server.log)"
check "shell-only work has no summary"   "no"  "$(has '^(0)-' server.log)"
check "server keeps running after exit"  "yes" "$(alive $SERVER_PID)"

printf 'ls\n' | "$ROOT/client" 127.0.0.1 $PORT > ctrld.log 2>&1
sleep 0.5
check "Ctrl-D ends only that client"     "yes" "$(has '^\[2\]<<< client disconnected$' server.log)"
check "server keeps running after it"    "yes" "$(alive $SERVER_PID)"

printf '"exit"\n' | "$ROOT/client" 127.0.0.1 $PORT > qexit.log 2>&1
sleep 0.5
check "quoted exit also disconnects"     "yes" "$(has '^\[3\]<<< client disconnected$' server.log)"

printf 'yes | head -n 200000\n' | "$ROOT/client" 127.0.0.1 $PORT > big.log 2>&1
check "large output arrives complete"    "200000" "$(grep -c 'y$' big.log)"
stop_server

# ---- error handling ----
echo; echo "== error handling"
start_server err.server
printf './demo\n./demo abc\n./nothing\ncat <\necho abc | unknowncmd | wc -l\ngrep zzz input.txt\necho fine\nexit\n' \
    | "$ROOT/client" 127.0.0.1 $PORT > err.log 2>&1
sleep 0.5
check "./demo shows usage"                 "yes" "$(has 'Usage: demo N' err.log)"
check "./demo abc shows an error"          "yes" "$(has 'ERROR: N must be a number' err.log)"
check "missing program is reported"        "yes" "$(has 'Command not found: ./nothing' err.log)"
check "missing redirect file name"         "yes" "$(has 'Input file not specified\|not specified' err.log)"
# Phase 3 feedback: an invalid command inside a pipeline must be logged with [ERROR]
check "pipe sequence: client message"      "yes" "$(has 'Command not found in pipe sequence\.' err.log)"
check "pipe sequence: [ERROR] in the log"  "yes" "$(has '^\[ERROR\] \[Client #1 - 127\.0\.0\.1:[0-9]*\] Command not found in pipe sequence\.$' err.server)"
check "missing program: [ERROR] in the log" "yes" "$(has '^\[ERROR\] \[Client #1 - 127\.0\.0\.1:[0-9]*\] Command not found: "\./nothing"$' err.server)"
check "bad demo argument: [ERROR] in the log" "yes" "$(has '^\[ERROR\] \[Client #1 - 127\.0\.0\.1:[0-9]*\] ERROR: N must be' err.server)"
check "exactly the five failures are logged" "5"  "$(count '^\[ERROR\]' err.server)"
check "silent grep and echo are not errors"  "0"  "$(grep -A3 'grep zzz\|echo fine' err.server | grep -c '\[ERROR\]')"
check "server survives bad input"          "yes" "$(alive $SERVER_PID)"
check "port already in use is reported"    "yes" "$("$ROOT/server" $PORT 2>&1 | grep -q 'bind' && echo yes)"
check "invalid port is rejected"           "yes" "$("$ROOT/server" abc 2>&1 | grep -q 'Invalid port' && echo yes)"
stop_server
check "client reports a missing server"    "yes" "$(printf 'ls\n' | "$ROOT/client" 127.0.0.1 $PORT 2>&1 | grep -q 'connect' && echo yes)"

# ---- PDF test scenario 1 ----
echo; echo "== scenario 1: three clients, shell commands"
start_server s1.server
client_bg 1 s1.c1 'pwd\n';             P1=$CPID
client_bg 1 s1.c2 'mkdir a\nls\n';     P2=$CPID
client_bg 1 s1.c3 'echo hello\n';      P3=$CPID
wait $P1 $P2 $P3; sleep 0.5
check "client 1 gets pwd"             "yes" "$(has "$(basename "$WORK")" s1.c1)"
check "client 3 gets hello"           "yes" "$(has 'hello' s1.c3)"
check "four shell tasks ended"        "4"   "$(count 'ended (-1)' s1.server)"
check "no shell task ever waits"      "0"   "$(count 'waiting' s1.server)"
stop_server

# ---- PDF test scenario 2 ----
echo; echo "== scenario 2: one command and two demo 12"
start_server s2.server
client_bg 0.5 s2.c1 'pwd\n';           P1=$CPID
client_bg 1   s2.c2 './demo 12\n';     P2=$CPID
client_bg 1.3 s2.c3 './demo 12\n';     P3=$CPID
sleep 2.8
n=$(grep -c 'Demo' s2.c2)
check "output is streamed line by line" "yes" "$([ $n -ge 1 ] && [ $n -le 4 ] && echo yes)"
wait $P1 $P2 $P3; sleep 0.5
check "first demo complete, no restart"  "yes" "$(demo_ok s2.c2 12)"
check "second demo complete, no restart" "yes" "$(demo_ok s2.c3 12)"
check "created with estimate 12"         "yes" "$(has '^(2)--- created (12)$' s2.server)"
check "first turn is 3 s (9 left)"       "yes" "$(has '^(2)--- waiting (9)$' s2.server)"
check "second turn is 7 s (2 left)"      "yes" "$(has '^(2)--- waiting (2)$' s2.server)"
check "resumed with remaining time"      "yes" "$(has '^(2)--- running (9)$' s2.server)"
check "summary order"                    "P2-P3-P2-P3-P2-P3" "$(order s2.server)"
check "summary times"                    "yes" "$(times_near s2.server '0 3 6 13 20 22 24')"
stop_server

# ---- PDF test scenario 3 ----
echo; echo "== scenario 3: demo 12, 10, 8"
start_server s3.server
client_bg 1   s3.c1 './demo 12\n';     P1=$CPID
client_bg 1.8 s3.c2 './demo 10\n';     P2=$CPID
client_bg 2.6 s3.c3 './demo 8\n';      P3=$CPID
wait $P1 $P2 $P3; sleep 0.5
check "demo 12 complete"                 "yes" "$(demo_ok s3.c1 12)"
check "demo 10 complete"                 "yes" "$(demo_ok s3.c2 10)"
check "demo 8 complete"                  "yes" "$(demo_ok s3.c3 8)"
check "shorter job preempts (10 < 11)"   "yes" "$(before '^(1)--- waiting (11)' '^(2)--- started (10)' s3.server)"
check "shorter job preempts (8 < 9)"     "yes" "$(before '^(2)--- waiting (9)' '^(3)--- started (8)' s3.server)"
check "summary order (SRJF, no repeat)"  "P1-P2-P3-P2-P3-P2-P1-P1" "$(order s3.server)"
check "summary times"                    "yes" "$(times_near s3.server '0 1 2 5 12 17 19 26 30')"
stop_server

# ---- shell priority over a running program ----
echo; echo "== shell command preempts a program"
start_server pre.server
client_bg 0.5 pre.c1 './demo 5\n';     P1=$CPID
client_bg 1.5 pre.c2 'echo urgent\n';  P2=$CPID
wait $P2
check "shell answered while demo runs"   "no"  "$(has 'Demo 5/5' pre.c1)"
wait $P1; sleep 0.5
check "program paused first"             "yes" "$(before '^(1)--- waiting' '^(2)--- started' pre.server)"
check "program resumed afterwards"       "yes" "$(before '^(2)--- ended' '^(1)--- running' pre.server)"
check "paused program lost no output"    "yes" "$(demo_ok pre.c1 5)"
check "summary includes the shell turn"  "P1-P2-P1" "$(order pre.server)"
stop_server

# ---- equal and larger estimates do not preempt ----
echo; echo "== equal or larger estimate does not preempt"
start_server eq.server
client_bg 0.5 eq.c1 './demo 5\n';      P1=$CPID
client_bg 0.6 eq.c2 './demo 5\n';      P2=$CPID
client_bg 0.7 eq.c3 './demo 9\n';      P3=$CPID
wait $P1 $P2 $P3; sleep 0.5
check "first turn runs its full quantum" "yes" "$(times_near eq.server '0 3 6 8 10 13 19')"
check "SRJF order, no repeat"            "P1-P2-P1-P2-P3-P3" "$(order eq.server)"
stop_server

# ---- preempted first turn uses the long quantum next ----
echo; echo "== preempted first turn gets 7 s next"
start_server q.server
client_bg 0.5 q.c1 './demo 11\n';      P1=$CPID
client_bg 1.3 q.c2 './demo 2\n';       P2=$CPID
wait $P1 $P2; sleep 0.5
check "order"                            "P1-P2-P1-P1" "$(order q.server)"
check "turn after preemption lasts 7 s"  "yes" "$(times_near q.server '0 1 3 10 13')"
check "finishing within first quantum"   "no"  "$(has '^(2)--- waiting' q.server)"
stop_server

# ---- shells are FIFO and never preempted; programs wait for them ----
echo; echo "== shell commands run to completion in arrival order"
start_server fifo.server
client_bg 0.5 fifo.c1 'sleep 3\n';     P1=$CPID
client_bg 1.0 fifo.c2 './demo 1\n';    P2=$CPID
client_bg 1.5 fifo.c3 'echo second\n'; P3=$CPID
client_bg 2.0 fifo.c4 'echo third\n';  P4=$CPID
wait $P1 $P2 $P3 $P4; sleep 0.5
check "running shell is not interrupted" "0"   "$(count 'waiting' fifo.server)"
check "second shell waits for the first" "yes" "$(before '^(1)--- ended' '^(3)--- started' fifo.server)"
check "shells served in arrival order"   "yes" "$(before '^(3)--- ended' '^(4)--- started' fifo.server)"
check "program waits for all shells"     "yes" "$(before '^(4)--- ended' '^(2)--- started' fifo.server)"
stop_server

# ---- unknown programs get the default estimate ----
echo; echo "== program with unknown burst time"
start_server un.server
printf './tests/hello\n' | "$ROOT/client" 127.0.0.1 $PORT > un.log 2>&1
sleep 0.5
check "unknown program runs"             "yes" "$(has 'Hello from ./hello' un.log)"
check "it gets the default estimate 5"   "yes" "$(has '^(1)--- created (5)$' un.server)"
printf '#!/bin/sh\nfor i in 1 2 3 4 5 6 7 8; do echo tick $i; sleep 1; done\n' > long.sh
chmod +x long.sh
printf './long.sh\n' | "$ROOT/client" 127.0.0.1 $PORT > long.log 2>&1
check "outlasting the estimate is fine"  "8" "$(grep -c 'tick' long.log)"
stop_server

# ---- disconnects ----
echo; echo "== disconnect while running, queued and suspended"
start_server dc.server
client_bg 0.5 dc.c1 './demo 31\n';     P1=$CPID
client_bg 1.0 dc.c2 './demo 41\n';     P2=$CPID
sleep 1.5
kill $P2; sleep 0.5
check "queued task is cancelled"         "yes" "$(has '^(2)--- killed' dc.server)"
check "it never started"                 "no"  "$(has '^(2)--- started' dc.server)"
kill $P1; sleep 0.5
check "running task is killed"           "yes" "$(has '^(1)--- killed' dc.server)"
check "its process is gone"              "0"   "$(procs 31)"

client_bg 0.1 dc.c3 './demo 33\n';     P3=$CPID
client_bg 1.0 dc.c4 './demo 4\n';      P4=$CPID
sleep 2
check "demo 33 is suspended"             "yes" "$(has '^(3)--- waiting' dc.server)"
check "suspended process still exists"   "1"   "$(procs 33)"
kill $P3; sleep 0.5
check "suspended task is killed"         "yes" "$(has '^(3)--- killed' dc.server)"
check "its process is gone too"          "0"   "$(procs 33)"
wait $P4
check "other client is unaffected"       "yes" "$(demo_ok dc.c4 4)"
check "server accepts new clients"       "yes" "$(printf 'echo again\n' | "$ROOT/client" 127.0.0.1 $PORT | grep -q again && echo yes)"

client_bg 0.1 dc.c6 'sleep 47\n';      P6=$CPID
sleep 1; kill $P6; sleep 0.5
check "running shell of a gone client dies" "0" "$(ps -u "$(id -u)" -o args | grep -c '^sleep 47$')"

client_bg 0.1 dc.c7 './demo 43\n';     P7=$CPID
sleep 1
stop_server
sleep 0.5
check "stopping the server ends programs" "0" "$(procs 43)"
wait $P7 2>/dev/null
check "client notices the server is gone" "yes" "$(has 'Server closed the connection' dc.c7)"

cd "$ROOT" && rm -rf "$WORK"
echo; echo "$PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
