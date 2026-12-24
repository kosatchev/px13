#!/bin/bash
set -euo pipefail
# Isolate the simulated configuration on each run, including repeated CTest runs.
work=$(mktemp -d "$2/events.XXXXXX")
cd "$work"
ulimit -c 0
"$1"
