# 将项目文件打包
tar -czf - . | ssh -p 6011 controller@59.64.78.75 "cat > /home/controller/rs_lrc_new.tar.gz"

# 对文件解压缩到指令目录
tar -zxvf /home/controller/rs_lrc_new.tar.gz -C /home/controller/

# 传输变化的文件
rsync -avzP -e 'ssh -p 6011' --exclude='.vs' --exclude='.git' /home/ztao/rs_lrc_new controller@59.64.78.75:/home/controller/

# 修改config.ini并将文件上传更新
scp -P 6000 /home/ztao/rs_lrc_new/project/config.ini controller@59.64.78.75:/home/controller/rs_lrc_new/project/config.ini
