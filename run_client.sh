# run client
export LD_LIBRARY_PATH=$(pwd)/project/third_party/jerasure/lib:$(pwd)/project/third_party/gf-complete/lib:$LD_LIBRARY_PATH
./project/build/run_client 100 config.ini
# kill coordinator
pkill -9 run_coordinator
# unlimit bandwidth
# sh exp.sh 4
# kill datanodes and proxies
sh exp.sh 0

