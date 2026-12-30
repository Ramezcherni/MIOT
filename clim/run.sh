#!/usr/bin/env bash
cd "$(dirname "$0")"
python mosquitto/broker_local.py &
sleep 2
python server.py
