pkill -9 run_datanode
export LD_LIBRARY_PATH=/home/controller/rs_lrc_new/project/third_party/jerasure/lib:/home/controller/rs_lrc_new/project/third_party/gf-complete/lib:$LD_LIBRARY_PATH

./project/build/run_datanode 0.0.0.0 17550

