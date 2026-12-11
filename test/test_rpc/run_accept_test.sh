#!/bin/sh
# Server only listens; clients it has never seen reach it through utils/hub.
# Two clients run at the same time, then a third one with new ids, as a caller
# recreated with a different identity would. Fails if any process fails.
# Usage: run_accept_test.sh <build dir>
BUILD=$1
status=0

"$BUILD/utils/ipc_hub" > /dev/null &
HUB=$!
sleep 1
timeout 60 "$BUILD/test/rpc_server" listen 3 &
SERVER=$!
sleep 1

timeout 60 "$BUILD/test/rpc_client" 1.0.0.2 8081 0 &
CLIENT_A=$!
timeout 60 "$BUILD/test/rpc_client" 1.0.0.3 8082 0 &
CLIENT_B=$!
wait $CLIENT_A || status=1
wait $CLIENT_B || status=1

timeout 60 "$BUILD/test/rpc_client" 1.0.0.4 8083 1 || status=1
wait $SERVER || status=1

kill $HUB
if [ $status -eq 0 ]; then echo "ACCEPT TEST PASS"; else echo "ACCEPT TEST FAILED"; fi
exit $status
