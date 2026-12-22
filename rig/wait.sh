#!/bin/sh
# wait.sh <run file> [seconds]: until the fight has loaded
for i in $(seq $((${2:-90}*2))); do grep -q 'complete":true' $1 && exit 0; sleep 0.5; done; echo "not loaded"; exit 1
