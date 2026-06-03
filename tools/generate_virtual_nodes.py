#!/usr/bin/env python3
"""
虚拟节点配置生成脚本
用于在本地测试环境中生成虚拟节点信息
"""

import json
import xml.etree.ElementTree as ET
from xml.dom import minidom
import argparse
import os


class VirtualNodeGenerator:
    def __init__(self, num_clusters, nodes_per_cluster, base_port=8000):
        """
        初始化虚拟节点生成器
        
        Args:
            num_clusters: 集群数量
            nodes_per_cluster: 每个集群的节点数
            base_port: 起始端口号
        """
        self.num_clusters = num_clusters
        self.nodes_per_cluster = nodes_per_cluster
        self.base_port = base_port
        self.base_ip = "127.0.0.1"  # 本地虚拟节点使用localhost
        
        self.coordinator_port = 12121
        self.client_port = 21212
        self.proxy_port_offset = 500
        self.datanode_port_offset = 1000
        
    def generate_cluster_config(self):
        """生成集群配置信息"""
        config = {
            "coordinator": {
                "ip": self.base_ip,
                "port": self.coordinator_port
            },
            "clusters": []
        }
        
        current_port = self.base_port
        
        for cluster_id in range(self.num_clusters):
            cluster = {
                "cluster_id": cluster_id,
                "proxy": {
                    "ip": self.base_ip,
                    "port": self.base_port + cluster_id * 1000 + self.proxy_port_offset
                },
                "nodes": []
            }
            
            for node_id in range(self.nodes_per_cluster):
                global_node_id = cluster_id * self.nodes_per_cluster + node_id
                node = {
                    "node_id": global_node_id,
                    "local_node_id": node_id,
                    "ip": self.base_ip,
                    "port": self.base_port + global_node_id + self.datanode_port_offset,
                    "cluster_id": cluster_id
                }
                cluster["nodes"].append(node)
            
            config["clusters"].append(cluster)
        
        return config
    
    def generate_xml_config(self, output_file="cluster_config.xml"):
        """生成XML格式的集群配置"""
        config = self.generate_cluster_config()
        
        # 创建根元素
        root = ET.Element("Configuration")
        
        # 添加Coordinator
        coordinator = ET.SubElement(root, "Coordinator")
        coord_ip = ET.SubElement(coordinator, "IP")
        coord_ip.text = config["coordinator"]["ip"]
        coord_port = ET.SubElement(coordinator, "Port")
        coord_port.text = str(config["coordinator"]["port"])
        
        # 添加Clusters
        clusters = ET.SubElement(root, "Clusters")
        
        for cluster_info in config["clusters"]:
            cluster = ET.SubElement(clusters, "Cluster")
            cluster.set("id", str(cluster_info["cluster_id"]))
            
            # Proxy信息
            proxy = ET.SubElement(cluster, "Proxy")
            proxy_ip = ET.SubElement(proxy, "IP")
            proxy_ip.text = cluster_info["proxy"]["ip"]
            proxy_port = ET.SubElement(proxy, "Port")
            proxy_port.text = str(cluster_info["proxy"]["port"])
            
            # Nodes信息
            nodes = ET.SubElement(cluster, "Nodes")
            for node_info in cluster_info["nodes"]:
                node = ET.SubElement(nodes, "Node")
                node.set("id", str(node_info["node_id"]))
                node.set("local_id", str(node_info["local_node_id"]))
                
                node_ip = ET.SubElement(node, "IP")
                node_ip.text = node_info["ip"]
                node_port = ET.SubElement(node, "Port")
                node_port.text = str(node_info["port"])
        
        # 美化XML输出
        xml_str = ET.tostring(root, encoding='utf-8')
        dom = minidom.parseString(xml_str)
        pretty_xml = dom.toprettyxml(indent="  ")
        
        # 写入文件
        with open(output_file, 'w') as f:
            f.write(pretty_xml)
        
        print(f"✓ XML configuration generated: {output_file}")
        return output_file
    
    def generate_json_config(self, output_file="cluster_config.json"):
        """生成JSON格式的集群配置"""
        config = self.generate_cluster_config()
        
        with open(output_file, 'w') as f:
            json.dump(config, f, indent=2)
        
        print(f"✓ JSON configuration generated: {output_file}")
        return output_file
    
    def generate_run_scripts(self, output_dir="."):
        """生成启动脚本"""
        config = self.generate_cluster_config()
        
        # 生成启动所有proxy和datanode的脚本
        script_content = "#!/bin/bash\n\n"
        script_content += "# Auto-generated script to start all proxies and datanodes\n\n"
        script_content += "PROJECT_DIR=$(cd \"$(dirname \"$0\")/../project\" && pwd)\n\n"
        
        # 启动所有proxy
        script_content += "echo \"Starting proxies...\"\n"
        for cluster_info in config["clusters"]:
            cluster_id = cluster_info["cluster_id"]
            proxy_port = cluster_info["proxy"]["port"]
            script_content += f"$PROJECT_DIR/build/run_proxy {cluster_id} {proxy_port} &\n"
            script_content += "sleep 0.5\n"
        
        script_content += "\necho \"Starting datanodes...\"\n"
        # 启动所有datanode
        for cluster_info in config["clusters"]:
            for node_info in cluster_info["nodes"]:
                node_id = node_info["node_id"]
                node_port = node_info["port"]
                cluster_id = node_info["cluster_id"]
                script_content += f"$PROJECT_DIR/build/run_datanode {node_id} {cluster_id} {node_port} &\n"
                script_content += "sleep 0.1\n"
        
        script_content += "\necho \"All nodes started!\"\n"
        script_content += "echo \"To stop all nodes, run: ./kill_all_nodes.sh\"\n"
        
        script_file = os.path.join(output_dir, "start_all_nodes.sh")
        with open(script_file, 'w') as f:
            f.write(script_content)
        os.chmod(script_file, 0o755)
        
        print(f"✓ Start script generated: {script_file}")
        
        # 生成停止脚本
        kill_script = "#!/bin/bash\n\n"
        kill_script += "# Auto-generated script to stop all nodes\n\n"
        kill_script += "echo \"Stopping all nodes...\"\n"
        kill_script += "pkill -f run_proxy\n"
        kill_script += "pkill -f run_datanode\n"
        kill_script += "pkill -f run_coordinator\n"
        kill_script += "echo \"All nodes stopped!\"\n"
        
        kill_file = os.path.join(output_dir, "kill_all_nodes.sh")
        with open(kill_file, 'w') as f:
            f.write(kill_script)
        os.chmod(kill_file, 0o755)
        
        print(f"✓ Kill script generated: {kill_file}")
        
        return script_file, kill_file
    
    def print_summary(self):
        """打印配置摘要"""
        config = self.generate_cluster_config()
        
        print("\n" + "="*60)
        print("Virtual Node Configuration Summary")
        print("="*60)
        print(f"Number of clusters: {self.num_clusters}")
        print(f"Nodes per cluster: {self.nodes_per_cluster}")
        print(f"Total nodes: {self.num_clusters * self.nodes_per_cluster}")
        print(f"Base IP: {self.base_ip}")
        print(f"Coordinator: {config['coordinator']['ip']}:{config['coordinator']['port']}")
        
        print("\nCluster Details:")
        for cluster_info in config["clusters"]:
            print(f"  Cluster {cluster_info['cluster_id']}:")
            print(f"    Proxy: {cluster_info['proxy']['ip']}:{cluster_info['proxy']['port']}")
            print(f"    Nodes: {len(cluster_info['nodes'])} nodes (ports {cluster_info['nodes'][0]['port']}-{cluster_info['nodes'][-1]['port']})")
        
        print("="*60 + "\n")


def main():
    parser = argparse.ArgumentParser(
        description="Generate virtual node configuration for local testing"
    )
    parser.add_argument(
        "--clusters", 
        type=int, 
        default=5,
        help="Number of clusters (default: 5)"
    )
    parser.add_argument(
        "--nodes-per-cluster",
        type=int,
        default=10,
        help="Number of nodes per cluster (default: 10)"
    )
    parser.add_argument(
        "--base-port",
        type=int,
        default=8000,
        help="Base port number (default: 8000)"
    )
    parser.add_argument(
        "--output-dir",
        type=str,
        default=".",
        help="Output directory for generated files (default: current directory)"
    )
    parser.add_argument(
        "--format",
        type=str,
        choices=["xml", "json", "both"],
        default="both",
        help="Output format: xml, json, or both (default: both)"
    )
    
    args = parser.parse_args()
    
    # 创建生成器
    generator = VirtualNodeGenerator(
        num_clusters=args.clusters,
        nodes_per_cluster=args.nodes_per_cluster,
        base_port=args.base_port
    )
    
    # 创建输出目录
    os.makedirs(args.output_dir, exist_ok=True)
    
    # 生成配置文件
    if args.format in ["xml", "both"]:
        xml_file = os.path.join(args.output_dir, "cluster_config.xml")
        generator.generate_xml_config(xml_file)
    
    if args.format in ["json", "both"]:
        json_file = os.path.join(args.output_dir, "cluster_config.json")
        generator.generate_json_config(json_file)
    
    # 生成启动脚本
    generator.generate_run_scripts(args.output_dir)
    
    # 打印摘要
    generator.print_summary()
    
    print("✓ All files generated successfully!")
    print(f"\nNext steps:")
    print(f"  1. Review the generated configuration files in {args.output_dir}")
    print(f"  2. Run './start_all_nodes.sh' to start all virtual nodes")
    print(f"  3. Run your experiments")
    print(f"  4. Run './kill_all_nodes.sh' to stop all nodes")


if __name__ == "__main__":
    main()
