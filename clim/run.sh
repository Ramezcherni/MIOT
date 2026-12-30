#!/usr/bin/env bash
cd "$(dirname "$0")"
python mosquitto/broker_local.py &
BROKER_PID=$!
sleep 2
python server.py
kill "$BROKER_PID" 2>/dev/null