#include "RTSPServer.h"
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <random>
#include <chrono>
#include <iostream>
#include <sstream>

RTSPServer::RTSPServer(int port)
    : port_(port), serverSocket_(-1), running_(false),
      threadPool_(std::make_unique<ThreadPool>(MAX_CLIENTS)),
      mediaDirectory_("./") {
}

RTSPServer::~RTSPServer() {
    stop();
}

bool RTSPServer::start() {
    if (running_) {
        return true;
    }

    if (!createServerSocket()) {
        std::cerr << "Failed to create server socket" << std::endl;
        return false;
    }

    running_ = true;

    // 启动接受连接的线程
    threadPool_->enqueue([this] {
        acceptLoop();
    });

    std::cout << "RTSP Server started on port " << port_ << std::endl;
    return true;
}

void RTSPServer::stop() {
    if (!running_) {
        return;
    }

    running_ = false;

    if (serverSocket_ != -1) {
        close(serverSocket_);
        serverSocket_ = -1;
    }

    // 关闭所有会话
    std::lock_guard<std::mutex> lock(sessionsMutex_);
    for (auto& pair : sessions_) {
        closeSocket(pair.second->getClientSocket());
    }
    sessions_.clear();

    std::cout << "RTSP Server stopped" << std::endl;
}

bool RTSPServer::isRunning() const {
    return running_;
}

void RTSPServer::setMediaDirectory(const std::string& dir) {
    mediaDirectory_ = dir;
    if (!mediaDirectory_.empty() && mediaDirectory_.back() != '/') {
        mediaDirectory_ += '/';
    }
}

void RTSPServer::acceptLoop() {
    while (running_) {
        struct sockaddr_in clientAddr;
        socklen_t clientLen = sizeof(clientAddr);

        int clientSocket = accept(serverSocket_, (struct sockaddr*)&clientAddr, &clientLen);
        if (clientSocket < 0) {
            if (running_) {
                std::cerr << "Failed to accept client connection" << std::endl;
            }
            continue;
        }

        std::cout << "New client connected: " << inet_ntoa(clientAddr.sin_addr) << std::endl;

        // 使用线程池处理客户端
        threadPool_->enqueue([this, clientSocket] {
            handleClient(clientSocket);
        });
    }
}

void RTSPServer::handleClient(int clientSocket) {
    auto session = createSession(clientSocket);
    session->setClientIP(getClientIP(clientSocket));

    char buffer[BUFFER_SIZE];

    while (running_) {
        ssize_t bytesReceived = recv(clientSocket, buffer, BUFFER_SIZE - 1, 0);
        if (bytesReceived <= 0) {
            break; // 客户端断开连接
        }

        buffer[bytesReceived] = '\0';
        std::string message(buffer);

        handleRTSPMessage(message, session);
    }

    // 清理会话
    removeSession(session->getSessionId());
    closeSocket(clientSocket);
}

void RTSPServer::handleRTSPMessage(const std::string& message, std::shared_ptr<RTSPSession> session) {
    RTSPRequest request;
    if (!request.parse(message)) {
        RTSPReply reply = RTSPReply::badRequest(0);
        sendString(session->getClientSocket(), reply.toString());
        return;
    }

    RTSPReply reply;

    switch (request.getMethod()) {
        case RTSPMethod::OPTIONS:
            reply = handleOptions(request);
            break;
        case RTSPMethod::DESCRIBE:
            reply = handleDescribe(request);
            break;
        case RTSPMethod::SETUP:
            reply = handleSetup(request, session);
            break;
        case RTSPMethod::PLAY:
            reply = handlePlay(request, session);
            break;
        case RTSPMethod::TEARDOWN:
            reply = handleTeardown(request, session);
            break;
        default:
            reply = RTSPReply::badRequest(request.getCSeq());
            break;
    }

    sendString(session->getClientSocket(), reply.toString());
}

RTSPReply RTSPServer::handleOptions(const RTSPRequest& request) {
    RTSPReply reply = RTSPReply::ok(request.getCSeq());
    reply.setHeader("Public", "OPTIONS, DESCRIBE, SETUP, PLAY, TEARDOWN");
    return reply;
}

RTSPReply RTSPServer::handleDescribe(const RTSPRequest& request) {
    std::string uri = request.getUri();

    // 提取文件名
    size_t lastSlash = uri.find_last_of('/');
    std::string filename = (lastSlash != std::string::npos) ? uri.substr(lastSlash + 1) : uri;

    std::string fullPath = mediaDirectory_ + filename;

    // 检查文件是否存在
    MediaFile mediaFile(fullPath);
    if (!mediaFile.open()) {
        return RTSPReply::notFound(request.getCSeq());
    }
    mediaFile.close();

    RTSPReply reply = RTSPReply::ok(request.getCSeq());
    reply.setHeader("Content-Type", "application/sdp");

    std::string sdp = generateSDP(filename);
    reply.setBody(sdp);

    return reply;
}

RTSPReply RTSPServer::handleSetup(const RTSPRequest& request, std::shared_ptr<RTSPSession> session) {
    std::string transport = request.getHeader("Transport");
    if (transport.empty()) {
        return RTSPReply::badRequest(request.getCSeq());
    }

    int rtpPort, rtcpPort;
    if (!parseTransport(transport, rtpPort, rtcpPort)) {
        return RTSPReply::badRequest(request.getCSeq());
    }

    session->setRTPPort(rtpPort);
    session->setRTCPPort(rtcpPort);
    session->setState(RTSPSession::READY);

    // 提取媒体文件名
    std::string uri = request.getUri();
    size_t lastSlash = uri.find_last_of('/');
    std::string filename = (lastSlash != std::string::npos) ? uri.substr(lastSlash + 1) : uri;
    session->setMediaFile(mediaDirectory_ + filename);

    RTSPReply reply = RTSPReply::ok(request.getCSeq(), session->getSessionId());
    reply.setHeader("Transport", "RTP/AVP;unicast;client_port=" + std::to_string(rtpPort) + "-" + std::to_string(rtcpPort));

    return reply;
}

RTSPReply RTSPServer::handlePlay(const RTSPRequest& request, std::shared_ptr<RTSPSession> session) {
    if (session->getState() != RTSPSession::READY) {
        return RTSPReply::badRequest(request.getCSeq());
    }

    session->setState(RTSPSession::PLAYING);

    // 开始流媒体传输
    threadPool_->enqueue([this, session] {
        startStreaming(session);
    });

    RTSPReply reply = RTSPReply::ok(request.getCSeq(), session->getSessionId());
    return reply;
}

RTSPReply RTSPServer::handleTeardown(const RTSPRequest& request, std::shared_ptr<RTSPSession> session) {
    session->setState(RTSPSession::INIT);

    RTSPReply reply = RTSPReply::ok(request.getCSeq(), session->getSessionId());
    return reply;
}

std::shared_ptr<RTSPSession> RTSPServer::createSession(int clientSocket) {
    std::string sessionId = generateSessionId();
    auto session = std::make_shared<RTSPSession>(sessionId, clientSocket);

    std::lock_guard<std::mutex> lock(sessionsMutex_);
    sessions_[sessionId] = session;

    return session;
}

std::shared_ptr<RTSPSession> RTSPServer::findSession(const std::string& sessionId) {
    std::lock_guard<std::mutex> lock(sessionsMutex_);
    auto it = sessions_.find(sessionId);
    return (it != sessions_.end()) ? it->second : nullptr;
}

void RTSPServer::removeSession(const std::string& sessionId) {
    std::lock_guard<std::mutex> lock(sessionsMutex_);
    sessions_.erase(sessionId);
}

void RTSPServer::startStreaming(std::shared_ptr<RTSPSession> session) {
    MediaFile mediaFile(session->getMediaFile());
    if (!mediaFile.open()) {
        std::cerr << "Failed to open media file: " << session->getMediaFile() << std::endl;
        return;
    }

    RTPHelper rtpHelper;
    rtpHelper.setPayloadType(96); // H.264

    // 创建 UDP socket 用于发送 RTP 包
    int udpSocket = socket(AF_INET, SOCK_DGRAM, 0);
    if (udpSocket < 0) {
        std::cerr << "Failed to create UDP socket" << std::endl;
        return;
    }

    struct sockaddr_in clientAddr;
    clientAddr.sin_family = AF_INET;
    clientAddr.sin_port = htons(session->getRTPPort());
    inet_pton(AF_INET, session->getClientIP().c_str(), &clientAddr.sin_addr);

    uint32_t timestamp = 0;
    const uint32_t timestampIncrement = 3600; // 90kHz / 25fps

    std::cout << "Started streaming to " << session->getClientIP() << ":" << session->getRTPPort() << std::endl;

    while (session->getState() == RTSPSession::PLAYING && !mediaFile.isEof()) {
        auto frameData = mediaFile.readNextFrame();
        if (frameData.empty()) {
            break;
        }

        auto rtpPackets = rtpHelper.packetizeH264(frameData, timestamp);

        for (const auto& packet : rtpPackets) {
            sendto(udpSocket, packet.data(), packet.size(), 0,
                   (struct sockaddr*)&clientAddr, sizeof(clientAddr));
        }

        timestamp += timestampIncrement;

        // 控制发送速率 (约25fps)
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
    }

    close(udpSocket);
    std::cout << "Streaming stopped for session: " << session->getSessionId() << std::endl;
}

std::string RTSPServer::generateSessionId() {
    std::random_device rd;
    std::mt19937 gen(rd());
    std::uniform_int_distribution<> dis(100000, 999999);
    return std::to_string(dis(gen));
}

std::string RTSPServer::getClientIP(int socket) {
    struct sockaddr_in addr;
    socklen_t len = sizeof(addr);
    if (getpeername(socket, (struct sockaddr*)&addr, &len) == 0) {
        return inet_ntoa(addr.sin_addr);
    }
    return "127.0.0.1";
}

std::string RTSPServer::getServerIP() {
    // 获取服务器的实际 IP 地址
    int sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock == -1) {
        return "127.0.0.1";
    }

    struct sockaddr_in server_addr;
    server_addr.sin_family = AF_INET;
    server_addr.sin_addr.s_addr = inet_addr("8.8.8.8"); // 使用 Google DNS
    server_addr.sin_port = htons(53);

    if (connect(sock, (struct sockaddr*)&server_addr, sizeof(server_addr)) == -1) {
        close(sock);
        return "127.0.0.1";
    }

    struct sockaddr_in local_addr;
    socklen_t len = sizeof(local_addr);
    if (getsockname(sock, (struct sockaddr*)&local_addr, &len) == -1) {
        close(sock);
        return "127.0.0.1";
    }

    close(sock);
    return inet_ntoa(local_addr.sin_addr);
}

bool RTSPServer::parseTransport(const std::string& transport, int& rtpPort, int& rtcpPort) {
    size_t clientPortPos = transport.find("client_port=");
    if (clientPortPos == std::string::npos) {
        return false;
    }

    std::string portStr = transport.substr(clientPortPos + 12);
    size_t dashPos = portStr.find('-');
    if (dashPos == std::string::npos) {
        return false;
    }

    try {
        rtpPort = std::stoi(portStr.substr(0, dashPos));
        rtcpPort = std::stoi(portStr.substr(dashPos + 1));
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

std::string RTSPServer::generateSDP(const std::string& filename) {
    std::ostringstream oss;

    // 获取服务器的实际 IP 地址
    std::string serverIP = getServerIP();

    oss << "v=0\r\n";
    oss << "o=- 0 0 IN IP4 " << serverIP << "\r\n";
    oss << "s=" << filename << "\r\n";
    oss << "c=IN IP4 " << serverIP << "\r\n";
    oss << "t=0 0\r\n";
    oss << "m=video 0 RTP/AVP 96\r\n";
    oss << "a=rtpmap:96 H264/90000\r\n";
    oss << "a=control:*\r\n";

    return oss.str();
}

bool RTSPServer::createServerSocket() {
    serverSocket_ = socket(AF_INET, SOCK_STREAM, 0);
    if (serverSocket_ < 0) {
        return false;
    }

    int opt = 1;
    setsockopt(serverSocket_, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in serverAddr;
    serverAddr.sin_family = AF_INET;
    serverAddr.sin_addr.s_addr = INADDR_ANY;
    serverAddr.sin_port = htons(port_);

    if (bind(serverSocket_, (struct sockaddr*)&serverAddr, sizeof(serverAddr)) < 0) {
        close(serverSocket_);
        serverSocket_ = -1;
        return false;
    }

    if (listen(serverSocket_, MAX_CLIENTS) < 0) {
        close(serverSocket_);
        serverSocket_ = -1;
        return false;
    }

    return true;
}

void RTSPServer::closeSocket(int socket) {
    if (socket >= 0) {
        close(socket);
    }
}

bool RTSPServer::sendData(int socket, const std::vector<uint8_t>& data) {
    return send(socket, data.data(), data.size(), 0) == static_cast<ssize_t>(data.size());
}

bool RTSPServer::sendString(int socket, const std::string& data) {
    return send(socket, data.c_str(), data.length(), 0) == static_cast<ssize_t>(data.length());
}