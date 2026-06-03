#!/bin/bash

# Auto-generated script to start all proxies and datanodes

PROJECT_DIR=$(cd "$(dirname "$0")/../project" && pwd)

echo "Starting proxies..."
$PROJECT_DIR/build/run_proxy 0 8500 &
sleep 0.5
$PROJECT_DIR/build/run_proxy 1 9500 &
sleep 0.5
$PROJECT_DIR/build/run_proxy 2 10500 &
sleep 0.5
$PROJECT_DIR/build/run_proxy 3 11500 &
sleep 0.5
$PROJECT_DIR/build/run_proxy 4 12500 &
sleep 0.5

echo "Starting datanodes..."
$PROJECT_DIR/build/run_datanode 0 0 9000 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 1 0 9001 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 2 0 9002 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 3 0 9003 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 4 0 9004 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 5 0 9005 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 6 0 9006 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 7 0 9007 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 8 0 9008 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 9 0 9009 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 10 1 9010 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 11 1 9011 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 12 1 9012 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 13 1 9013 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 14 1 9014 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 15 1 9015 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 16 1 9016 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 17 1 9017 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 18 1 9018 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 19 1 9019 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 20 2 9020 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 21 2 9021 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 22 2 9022 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 23 2 9023 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 24 2 9024 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 25 2 9025 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 26 2 9026 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 27 2 9027 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 28 2 9028 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 29 2 9029 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 30 3 9030 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 31 3 9031 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 32 3 9032 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 33 3 9033 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 34 3 9034 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 35 3 9035 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 36 3 9036 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 37 3 9037 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 38 3 9038 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 39 3 9039 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 40 4 9040 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 41 4 9041 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 42 4 9042 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 43 4 9043 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 44 4 9044 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 45 4 9045 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 46 4 9046 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 47 4 9047 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 48 4 9048 &
sleep 0.1
$PROJECT_DIR/build/run_datanode 49 4 9049 &
sleep 0.1

echo "All nodes started!"
echo "To stop all nodes, run: ./kill_all_nodes.sh"
