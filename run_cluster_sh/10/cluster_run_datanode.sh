pkill -9 run_datanode
export LD_LIBRARY_PATH=/root/rs_lrc_new/project/third_party/jerasure/lib:/root/rs_lrc_new/project/third_party/gf-complete/lib:$LD_LIBRARY_PATH

./project/build/run_datanode 0.0.0.0 17550

