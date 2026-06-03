#!/bin/bash

# Auto-generated script to stop all nodes

echo "Stopping all nodes..."
pkill -f run_proxy
pkill -f run_datanode
pkill -f run_coordinator
echo "All nodes stopped!"
