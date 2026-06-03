pkill -9 run_proxy
export LD_LIBRARY_PATH=/root/rs_lrc_new/project/third_party/jerasure/lib:/root/rs_lrc_new/project/third_party/gf-complete/lib:$LD_LIBRARY_PATH

./project/build/run_proxy 0.0.0.0 32406 192.168.0.81:17550

