#include <iostream>
#include <signal.h>
#include <memory>
#include <csignal>
#include <thread>
#include <chrono>
#include "RTSPServer.h"

std::unique_ptr<RTSPServer> server;

void signalHandler(int sig) {
    std::cout << "\nReceived signal " << sig << ", shutting down server..." << std::endl;
    if (server) {
        server->stop();
    }
    exit(0);
}

int main(int argc, char* argv[]) {
    // 设置信号处理
    signal(SIGINT, signalHandler);
    signal(SIGTERM, signalHandler);

    int port = 554;
    std::string mediaDir = "./";
    std::string publicIP = "";  // 公网IP地址（用于远程部署）

    // 解析命令行参数
    for (int i = 1; i < argc; i++) {
        std::string arg = argv[i];
        if (arg == "-p" && i + 1 < argc) {
            port = std::stoi(argv[++i]);
        } else if (arg == "-d" && i + 1 < argc) {
            mediaDir = argv[++i];
        } else if (arg == "-i" && i + 1 < argc) {
            publicIP = argv[++i];
        } else if (arg == "-h" || arg == "--help") {
            std::cout << "RTSP Server Usage:" << std::endl;
            std::cout << "  " << argv[0] << " [options]" << std::endl;
            std::cout << "Options:" << std::endl;
            std::cout << "  -p <port>    Set RTSP server port (default: 554)" << std::endl;
            std::cout << "  -d <dir>     Set media directory (default: ./)" << std::endl;
            std::cout << "  -i <ip>      Set public IP address for remote deployment" << std::endl;
            std::cout << "  -h, --help   Show this help message" << std::endl;
            return 0;
        }
    }

    std::cout << "Starting RTSP Server..." << std::endl;
    std::cout << "Port: " << port << std::endl;
    std::cout << "Media Directory: " << mediaDir << std::endl;
    if (!publicIP.empty()) {
        std::cout << "Public IP: " << publicIP << std::endl;
    }

    server = std::make_unique<RTSPServer>(port);
    server->setMediaDirectory(mediaDir);

    // 如果指定了公网IP，则配置服务器使用该IP
    if (!publicIP.empty()) {
        server->setPublicIP(publicIP);
    }

    if (!server->start()) {
        std::cerr << "Failed to start RTSP server" << std::endl;
        return -1;
    }

    std::cout << "RTSP Server is running. Press Ctrl+C to stop." << std::endl;

    // 显示使用示例
    if (!publicIP.empty()) {
        std::cout << "Usage example (remote): rtsp://" << publicIP << ":" << port << "/test.h264" << std::endl;
    } else {
        std::cout << "Usage example (local): rtsp://127.0.0.1:" << port << "/test.h264" << std::endl;
    }

    // 保持程序运行
    while (server->isRunning()) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
    }

    return 0;
}