#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
bash ../driver/package.sh
bash packaging/build.sh
bash rollback/build.sh
bash tests/integration.sh
