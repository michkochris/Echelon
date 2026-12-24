#!/bin/bash
set -e

# Pre-clean stale sockets, A/B shm, and leftover test processes from prior runs
sudo rm -f /run/echelon/titan.sock /run/echelon/state.shm /run/omnivault/speech.sock
sudo pkill -9 -x sleep 2>/dev/null || true

# Setup Echelon directories (base /etc + runtime /run overlay)
sudo mkdir -p /etc/echelon/services /run/echelon/services

# Create test services (including /run overlay & socket activation test)
cat << 'EOF' | sudo tee /etc/echelon/services/oneshot_test.svc >/dev/null
name=oneshot_test
type=oneshot
exec=/bin/echo Oneshot is complete
EOF

cat << 'EOF' | sudo tee /etc/echelon/services/longrun_test.svc >/dev/null
name=longrun_test
type=longrun
exec=/bin/sleep 1000
after=oneshot_test
memory_max=32M
EOF

cat << 'EOF' | sudo tee /run/echelon/services/longrun_test.svc >/dev/null
memory_max=64M
listen_socket=unix:/run/echelon/longrun_test.sock
EOF

echo "==> Starting Tier 1 Solarus (/INIT) in non-PID 1 test mode..."
sudo ./_install/bin/omnivault init &
SOLARIS_PID=$!

sleep 2

echo "==> Checking control socket & A/B state.shm..."
sudo ls -la /run/echelon/titan.sock /run/echelon/state.shm

echo "==> Service List via echctl:"
sudo ./_install/bin/omnivault echctl list

echo "==> Service Status (oneshot & longrun):"
sudo ./_install/bin/omnivault echctl status oneshot_test
sudo ./_install/bin/omnivault echctl status longrun_test

echo "==> Fault Injection 1: Reload & Restart via echctl..."
sudo ./_install/bin/omnivault echctl reload longrun_test || true
sudo ./_install/bin/omnivault echctl restart longrun_test
sleep 1
sudo ./_install/bin/omnivault echctl status longrun_test

echo "==> Fault Injection 2: Kill Titan (SIGKILL) to verify A/B state.shm recovery..."
TITAN_PID=$(pgrep -f echelond | head -n 1 || true)
if [ -n "$TITAN_PID" ]; then
    sudo kill -KILL "$TITAN_PID"
    sleep 2
    sudo ./_install/bin/omnivault echctl list
fi

echo "==> Shutting down Tier 1 via SIGTERM (fast Stage D drain)..."
T0=$(date +%s%3N)
sudo kill -TERM "$SOLARIS_PID"
wait "$SOLARIS_PID" || true
T1=$(date +%s%3N)
echo "    Shutdown drain elapsed: $((T1 - T0))ms"

if [ ! -e /run/echelon/titan.sock ]; then
    echo "✅ Socket successfully cleaned up!"
else
    echo "❌ Socket still exists"
    sudo rm -f /run/echelon/titan.sock
fi

# Clean up test service files & child processes
sudo pkill -9 -x sleep 2>/dev/null || true
sudo rm -f /etc/echelon/services/oneshot_test.svc /etc/echelon/services/longrun_test.svc /run/echelon/services/longrun_test.svc /run/echelon/longrun_test.sock
