ARRAY=('node2' 'node3' 'node5' 'node6' 'node7' 'node8' 'node9' 'node10' 'node11' 'node12' 'node18')
# node2-node12：普通节点（运行datanode + proxy）
# node18：特殊节点（只运行datanode,协调器）
NUM=${#ARRAY[@]}
echo "cluster_number:"$NUM
NUM=`expr $NUM - 1`
SRC_PATH1=/root/rs_lrc_new/run_cluster_sh/
SRC_PATH2=/root/rs_lrc_new/project
# SRC_PATH3=/root/wondershaper  # 不需要，节点已有

DIS_DIR1=/root/rs_lrc_new
# DIS_DIR2=/home/controller/wondershaper  # 不需要，节点已有

# 用户名
REMOTE_USER="root" 

IF_SERVER=0
IF_REDIS=0
SERVER='redis-server'
if [ $IF_REDIS -eq 0 ]; then
    SERVER='memcached'
fi

# if simulate cross-cluster transfer
if [ $1 == 1 ]; then
    echo "cluster_number:"${#ARRAY[@]}
    for i in $(seq 0 $NUM)
    do
        temp=${ARRAY[$i]}
        echo $temp
        ssh $REMOTE_USER@$temp 'cd /root/rs_lrc_new;bash cluster_run_datanode.sh;'
        echo 'server&datanode process number:'
        ssh $REMOTE_USER@$temp 'ps -aux | grep' ${SERVER} '| wc -l;ps -aux | grep run_datanode | wc -l;'
    done
    for i in $(seq 0 $NUM)
    do
        temp=${ARRAY[$i]}
        echo $temp
        if [ $temp != 'node18' ]; then
          ssh $REMOTE_USER@$temp 'cd /root/rs_lrc_new; mkdir -p res; nohup bash cluster_run_proxy.sh >> res/proxy.log 2>&1 &'
          sleep 2
          echo 'proxy process number:'
          ssh  $REMOTE_USER@$temp 'ps -aux | grep run_proxy | wc -l'
        fi
    done
elif [ $1 == 5 ]; then
    echo "正在设置网络限速：eth0=1Gbps，lo=8Gbps..."

    for i in $(seq 0 $NUM)
    do
        temp=${ARRAY[$i]}
        echo "正在配置节点: $temp"

        ssh $REMOTE_USER@$temp "
            sudo tc qdisc del dev eth0 root 2>/dev/null
            sudo tc qdisc del dev lo root 2>/dev/null

            sudo tc qdisc add dev eth0 root tbf rate 1gbit burst 1gbit latency 100ms
            sudo tc qdisc add dev lo root tbf rate 8gbit burst 8gbit latency 100ms

            echo 'eth0 限速规则:'
            tc qdisc show dev eth0

            echo 'lo 限速规则:'
            tc qdisc show dev lo
        "

        echo "-> $temp 配置完成：eth0=1Gbps，lo=8Gbps"
    done

    echo "全集群限速配置完成：集群间 eth0=1Gbps，集群内 lo=8Gbps，比例为 8:1"
elif [ $1 == 6 ]; then
    echo "正在清空全集群 eth0 和 lo 的限速规则..."

    for i in $(seq 0 $NUM)
    do
        temp=${ARRAY[$i]}
        echo "正在恢复节点: $temp"

        ssh $REMOTE_USER@$temp "
            sudo tc qdisc del dev eth0 root 2>/dev/null
            sudo tc qdisc del dev lo root 2>/dev/null

            echo 'eth0 当前规则:'
            tc qdisc show dev eth0

            echo 'lo 当前规则:'
            tc qdisc show dev lo
        "

        echo "-> $temp 已恢复"
    done

    echo "全集群 eth0 和 lo 限速规则已清空"
else
    echo "cluster_number:"${#ARRAY[@]}
    for i in $(seq 0 $NUM)
    do
    temp=${ARRAY[$i]}
        echo $temp
        if [ $1 == 0 ]; then
            if [ $IF_SERVER == 1 ]; then
              if [ $temp == 'node18' ]; then
                  ssh $REMOTE_USER@$temp 'pkill -9 run_datanode;pkill -9' ${SERVER}
              else
                  ssh $REMOTE_USER@$temp 'pkill -9 run_datanode;pkill -9 run_proxy;pkill -9' ${SERVER}
              fi
            else
              if [ $temp == 'node18' ]; then
                  ssh $REMOTE_USER@$temp 'pkill -9 run_datanode;'
              else
                  ssh $REMOTE_USER@$temp 'pkill -9 run_datanode;pkill -9 run_proxy'
              fi
            fi
            echo 'pkill  all'
            ssh $REMOTE_USER@$temp 'ps -aux | grep' ${SERVER} '| wc -l'
            ssh $REMOTE_USER@$temp 'ps -aux | grep run_datanode | wc -l'
            ssh $REMOTE_USER@$temp 'ps -aux | grep run_proxy | wc -l'
        elif [ $1 == 2 ]; then
            ssh $REMOTE_USER@$temp 'mkdir -p' ${DIS_DIR1}
            # ssh $REMOTE_USER@$temp 'mkdir -p' ${DIS_DIR2}  # 节点已有wondershaper目录
            rsync -rtvpl ${SRC_PATH1}${i}/cluster_run_datanode.sh $REMOTE_USER@$temp:${DIS_DIR1}
            # sudo rsync -rtvpl /root/rs_lrc1/run_cluster_sh/0/cluster_run_datanode.sh controller@node2:/home/controller/rs_lrc_new_b

            if [ $temp != 'node18' ]; then
              rsync -rtvpl ${SRC_PATH1}${i}/cluster_run_proxy.sh $REMOTE_USER@$temp:${DIS_DIR1}
             # sudo rsync -rtvpl /root/rs_lrc1/run_cluster_sh/0/cluster_run_proxy.sh controller@node2:/home/controller/rs_lrc_new_b

            fi
            rsync -rtvpl ${SRC_PATH2} $REMOTE_USER@$temp:${DIS_DIR1}
            # sudo rsync -rtvpl /root/rs_lrc1/project controller@node2:/home/controller/rs_lrc1
            # rsync -rtvpl ${SRC_PATH3} $REMOTE_USER@$temp:${DIS_DIR2}  # 节点已有wondershaper，无需同步
        elif [ $1 == 3 ]; then   # if not simulate cross-cluster transfer
             ssh $REMOTE_USER@$temp 'sudo ./wondershaper/wondershaper/wondershaper -c -a ib0;sudo ./wondershaper/wondershaper/wondershaper -a ib0 -d 1000000 -u 1000000'
        elif [ $1 == 4 ]; then
            ssh $REMOTE_USER@$temp 'sudo ./wondershaper/wondershaper/wondershaper -c -a ib0;echo done'
        elif [ $1 == 7 ]; then
            echo "检查节点 $temp:"
            ssh $REMOTE_USER@$temp "ldd --version | head -1"
            echo "节点 $temp 系统信息:"
            ssh $REMOTE_USER@$temp "cat /etc/os-release | grep PRETTY_NAME"     
         elif [ $1 == 8 ]; then
            echo "正在为节点 $temp 一键安装 iperf3..."
            # 使用 -y 实现无人值守自动确认安装
            ssh $REMOTE_USER@$temp "sudo apt-get update -y >/dev/null && sudo apt-get install -y iperf3"
            echo "-> 节点 $temp 安装完成！"       
        fi
    done
fi