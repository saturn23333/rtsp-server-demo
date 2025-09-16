#include "RTSPServer.h"
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <random>
#include <chrono>
#include <cstring>
#include <iostream>
#include <sstream>
#include <iomanip>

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

    // 调试输出
    std::cout << "DEBUG: Received URI: [" << uri << "]" << std::endl;

    // 提取文件名
    size_t lastSlash = uri.find_last_of('/');
    std::string filename = (lastSlash != std::string::npos) ? uri.substr(lastSlash + 1) : uri;

    // 调试输出
    std::cout << "DEBUG: Extracted filename: [" << filename << "]" << std::endl;

    std::string fullPath = mediaDirectory_ + filename;

    // 调试输出
    std::cout << "DEBUG: Full path: [" << fullPath << "]" << std::endl;

    // 检查文件是否存在并提取SPS/PPS
    MediaFile mediaFile(fullPath);
    if (!mediaFile.open()) {
        return RTSPReply::notFound(request.getCSeq());
    }

    // 提取SPS和PPS
    std::string sps, pps;
    extractSPSandPPS(mediaFile, sps, pps);
    mediaFile.close();

    RTSPReply reply = RTSPReply::ok(request.getCSeq());
    reply.setHeader("Content-Type", "application/sdp");

    std::string sdp = generateSDP(filename, sps, pps);
    reply.setBody(sdp);

    return reply;
}

RTSPReply RTSPServer::handleSetup(const RTSPRequest& request, std::shared_ptr<RTSPSession> session) {
    std::string transport = request.getHeader("Transport");

    std::cout << "DEBUG SETUP: Transport header: [" << transport << "]" << std::endl;

    if (transport.empty()) {
        std::cout << "DEBUG SETUP: Transport header is empty!" << std::endl;
        return RTSPReply::badRequest(request.getCSeq());
    }

    int rtpPort, rtcpPort;
    if (!parseTransport(transport, rtpPort, rtcpPort)) {
        std::cout << "DEBUG SETUP: Failed to parse transport header: " << transport << std::endl;
        return RTSPReply::badRequest(request.getCSeq());
    }

    std::cout << "DEBUG SETUP: Parsed ports - RTP: " << rtpPort << ", RTCP: " << rtcpPort << std::endl;

    session->setRTPPort(rtpPort);
    session->setRTCPPort(rtcpPort);
    session->setState(RTSPSession::READY);

    // 提取媒体文件名
    std::string uri = request.getUri();

    // 调试输出
    std::cout << "DEBUG SETUP: Received URI: [" << uri << "]" << std::endl;

    // 移除可能的 /* 后缀
    size_t controlPos = uri.find("/*");
    if (controlPos != std::string::npos) {
        uri = uri.substr(0, controlPos);
        std::cout << "DEBUG SETUP: Cleaned URI: [" << uri << "]" << std::endl;
    }

    size_t lastSlash = uri.find_last_of('/');
    std::string filename = (lastSlash != std::string::npos) ? uri.substr(lastSlash + 1) : uri;

    // 调试输出
    std::cout << "DEBUG SETUP: Extracted filename: [" << filename << "]" << std::endl;

    std::string fullMediaPath = mediaDirectory_ + filename;

    // 调试输出
    std::cout << "DEBUG SETUP: Full media path: [" << fullMediaPath << "]" << std::endl;

    session->setMediaFile(fullMediaPath);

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

    std::cout << "Media file opened successfully, size: " << mediaFile.getFileSize() << " bytes" << std::endl;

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

    // 调试：显示要发送到的地址
    std::cout << "DEBUG: Client IP from session: " << session->getClientIP() << std::endl;
    std::cout << "DEBUG: RTP Port: " << session->getRTPPort() << std::endl;

    int result = inet_pton(AF_INET, session->getClientIP().c_str(), &clientAddr.sin_addr);
    if (result <= 0) {
        std::cerr << "ERROR: Invalid client IP address: " << session->getClientIP() << std::endl;
        return;
    }

    // 验证地址设置
    char addrStr[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &clientAddr.sin_addr, addrStr, INET_ADDRSTRLEN);
    std::cout << "DEBUG: Resolved target address: " << addrStr << ":" << ntohs(clientAddr.sin_port) << std::endl;

    uint32_t timestamp = 0;
    const uint32_t timestampIncrement = 3600; // 90kHz / 25fps

    int frameCount = 0;
    bool sentKeyFrame = false;

    std::cout << "Started streaming to " << session->getClientIP() << ":" << session->getRTPPort() << std::endl;

    while (session->getState() == RTSPSession::PLAYING) {
        auto frameData = mediaFile.readNextFrame();
        if (frameData.empty()) {
            std::cout << "End of file reached, restarting from beginning..." << std::endl;
            mediaFile.reset(); // 重新开始播放
            timestamp = 0; // 重置时间戳
            frameCount = 0; // 重置帧计数
            sentKeyFrame = false; // 重置关键帧标志
            continue;
        }

        frameCount++;

        // 检查NAL单元类型
        uint8_t nalType = frameData[0] & 0x1F;
        bool isKeyFrame = (nalType == 5) || (nalType == 7) || (nalType == 8); // IDR, SPS, PPS

        // 确保首先发送关键帧
        if (!sentKeyFrame && !isKeyFrame) {
            continue; // 跳过非关键帧直到找到关键帧
        }

        if (isKeyFrame) {
            sentKeyFrame = true;
        }

        // 只显示前几帧的详细信息，避免日志过多
        if (frameCount <= 10) {
            std::cout << "Frame " << frameCount << ": size=" << frameData.size() << " bytes";
            std::cout << ", NAL type=" << (int)nalType;

            // 显示前几个字节来检查NAL单元类型
            if (frameData.size() >= 4) {
                std::cout << ", header=[0x" << std::hex;
                for (int i = 0; i < std::min(4, (int)frameData.size()); i++) {
                    std::cout << static_cast<int>(frameData[i]);
                    if (i < 3) std::cout << " ";
                }
                std::cout << std::dec << "]";
            }
            std::cout << std::endl;
        } else if (frameCount % 100 == 0) {
            std::cout << "Sent " << frameCount << " frames..." << std::endl;
        }

        auto rtpPackets = rtpHelper.packetizeH264(frameData, timestamp);

        if (frameCount <= 10) {
            std::cout << "Generated " << rtpPackets.size() << " RTP packets" << std::endl;
        }

        for (size_t i = 0; i < rtpPackets.size(); i++) {
            const auto& packet = rtpPackets[i];

            // 显示前几个RTP包的详细信息
            if (frameCount <= 5 || (frameCount == 4 && rtpPackets.size() > 1)) {
                std::cout << "  RTP packet " << (i+1) << "/" << rtpPackets.size()
                         << ": size=" << packet.size() << " bytes";
                if (packet.size() >= 12) {
                    // RTP头部分析
                    uint16_t seqNum = ntohs(*reinterpret_cast<const uint16_t*>(packet.data() + 2));
                    uint32_t rtpTimestamp = ntohl(*reinterpret_cast<const uint32_t*>(packet.data() + 4));
                    uint8_t marker = packet[1] & 0x80;
                    std::cout << ", seq=" << seqNum << ", ts=" << rtpTimestamp << ", marker=" << (marker ? 1 : 0);
                }
                std::cout << std::endl;
            }

            ssize_t sent = sendto(udpSocket, packet.data(), packet.size(), 0,
                   (struct sockaddr*)&clientAddr, sizeof(clientAddr));
            if (sent < 0) {
                std::cerr << "ERROR: Failed to send RTP packet: " << strerror(errno) << std::endl;
                std::cerr << "Target: " << addrStr << ":" << ntohs(clientAddr.sin_port) << std::endl;
            } else if (sent != static_cast<ssize_t>(packet.size())) {
                std::cerr << "WARNING: Partial send - expected " << packet.size() << " bytes, sent " << sent << " bytes" << std::endl;
            } else if (frameCount <= 5 && i == 0) {
                std::cout << "  Successfully sent " << sent << " bytes to " << addrStr << ":" << ntohs(clientAddr.sin_port) << std::endl;
            }
        }

        timestamp += timestampIncrement;

        // 控制发送速率 (约25fps)
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
    }

    close(udpSocket);
    std::cout << "Streaming stopped for session: " << session->getSessionId() << std::endl;
    std::cout << "Total frames sent: " << frameCount << std::endl;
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
    std::cout << "DEBUG parseTransport: Input transport string: [" << transport << "]" << std::endl;

    // 检查是否是RTP over TCP模式 (interleaved)
    size_t interleavedPos = transport.find("interleaved=");
    if (interleavedPos != std::string::npos) {
        std::cout << "DEBUG parseTransport: Detected RTP over TCP (interleaved) mode" << std::endl;

        // 对于RTP over TCP，我们不需要UDP端口，但仍需要返回一些值
        // 这里我们暂时返回失败，因为我们的服务器目前不支持RTP over TCP
        std::cout << "DEBUG parseTransport: RTP over TCP not supported, rejecting request" << std::endl;
        return false;
    }

    // 处理RTP over UDP模式
    size_t clientPortPos = transport.find("client_port=");
    if (clientPortPos == std::string::npos) {
        std::cout << "DEBUG parseTransport: 'client_port=' not found in UDP mode" << std::endl;
        return false;
    }

    // 提取client_port=后面的部分
    std::string portStr = transport.substr(clientPortPos + 12);
    std::cout << "DEBUG parseTransport: Port string after client_port=: [" << portStr << "]" << std::endl;

    // 查找端口范围的分隔符，可能是'-'或者其他字符
    size_t dashPos = portStr.find('-');
    if (dashPos == std::string::npos) {
        std::cout << "DEBUG parseTransport: '-' not found in port string" << std::endl;
        return false;
    }

    // 提取端口号部分，需要处理可能的额外参数
    std::string rtpPortStr = portStr.substr(0, dashPos);
    std::string remainingStr = portStr.substr(dashPos + 1);

    // 查找RTCP端口号的结束位置（可能后面还有其他参数，用分号或空格分隔）
    std::string rtcpPortStr;
    size_t endPos = remainingStr.find_first_of(" ;\t\r\n");
    if (endPos != std::string::npos) {
        rtcpPortStr = remainingStr.substr(0, endPos);
    } else {
        rtcpPortStr = remainingStr;
    }

    std::cout << "DEBUG parseTransport: RTP port string: [" << rtpPortStr << "]" << std::endl;
    std::cout << "DEBUG parseTransport: RTCP port string: [" << rtcpPortStr << "]" << std::endl;

    try {
        rtpPort = std::stoi(rtpPortStr);
        rtcpPort = std::stoi(rtcpPortStr);
        std::cout << "DEBUG parseTransport: Successfully parsed UDP - RTP: " << rtpPort << ", RTCP: " << rtcpPort << std::endl;
        return true;
    } catch (const std::exception& e) {
        std::cout << "DEBUG parseTransport: Exception while parsing ports: " << e.what() << std::endl;
        return false;
    }
}

std::string RTSPServer::generateSDP(const std::string& filename, const std::string& sps, const std::string& pps) {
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

    // 如果有SPS/PPS参数，添加到SDP中
    if (!sps.empty() && !pps.empty()) {
        oss << "a=fmtp:96 profile-level-id=64001f;sprop-parameter-sets=" << sps << "," << pps << "\r\n";
        std::cout << "DEBUG: Added SPS/PPS to SDP: " << sps << "," << pps << std::endl;
    }

    oss << "a=control:rtsp://" << serverIP << ":" << port_ << "/" << filename << "\r\n";

    return oss.str();
}

void RTSPServer::extractSPSandPPS(MediaFile& mediaFile, std::string& sps, std::string& pps) {
    // 重置文件到开始
    mediaFile.reset();

    // 读取前几帧来查找SPS和PPS
    for (int i = 0; i < 20; i++) {
        auto frameData = mediaFile.readNextFrame();
        if (frameData.empty()) {
            break;
        }

        if (frameData.size() < 1) continue;

        uint8_t nalType = frameData[0] & 0x1F;

        if (nalType == 7) { // SPS
            sps = base64Encode(frameData);
            std::cout << "DEBUG: Found SPS, length: " << frameData.size() << std::endl;
        } else if (nalType == 8) { // PPS
            pps = base64Encode(frameData);
            std::cout << "DEBUG: Found PPS, length: " << frameData.size() << std::endl;
        }

        // 如果找到了SPS和PPS就退出
        if (!sps.empty() && !pps.empty()) {
            break;
        }
    }

    // 重置文件到开始，准备流式传输
    mediaFile.reset();
}

std::string RTSPServer::base64Encode(const std::vector<uint8_t>& data) {
    static const std::string base64_chars =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

    std::string result;
    int val = 0, valb = -6;

    for (uint8_t c : data) {
        val = (val << 8) + c;
        valb += 8;
        while (valb >= 0) {
            result.push_back(base64_chars[(val >> valb) & 0x3F]);
            valb -= 6;
        }
    }

    if (valb > -6) {
        result.push_back(base64_chars[((val << 8) >> (valb + 8)) & 0x3F]);
    }

    while (result.size() % 4) {
        result.push_back('=');
    }

    return result;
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