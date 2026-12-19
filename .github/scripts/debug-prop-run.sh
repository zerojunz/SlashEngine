#!/usr/bin/env bash
limit=$1
shift
start=$(date +%s)
./slash_tests "$@" -d 2>&1 | grep -E 'TIMING|test cases|ERROR|FAILED|ran for|[0-9.]+ s: ' &
sleep 1
pid=$(pgrep -n slash_tests)
echo "pid $pid"
next=60
while kill -0 "$pid" 2>/dev/null; do
    now=$(( $(date +%s) - start ))
    if [ "$now" -ge "$next" ]; then
        echo "=== stacks at ${now}s"
        sudo eu-stack -p "$pid" 2>&1 | grep -vE '^\s*$' | head -400
        next=$(( next + 120 ))
    fi
    if [ "$now" -ge "$limit" ]; then
        echo "=== stopping at ${now}s"
        kill "$pid"
        break
    fi
    sleep 5
done
wait
echo "took $(( $(date +%s) - start )) s"
