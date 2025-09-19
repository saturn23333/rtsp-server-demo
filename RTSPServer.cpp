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
#include <cctype>

RTSPServer::RTSPServer(int port)
    : port_(port), serverSocket_(-1), running_(false),
      threadPool_(std::make_unique<ThreadPool>(MAX_CLIENTS)),
      mediaDirectory_("./"), rtpPortMin_(50000), rtpPortMax_(50099), currentRtpPort_(50000) {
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

void RTSPServer::setPublicIP(const std::string& publicIP) {
    publicIP_ = publicIP;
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

        // 检查是否是interleaved数据（以$开头）
        if (bytesReceived >= 4 && buffer[0] == '$') {
            // 这是RTP/RTCP interleaved数据，忽略处理
            continue;
        }

        // 检查是否是文本数据（RTSP消息通常以字母开头）
        if (bytesReceived > 0 && (isalpha(buffer[0]) || buffer[0] == '\r' || buffer[0] == '\n')) {
            buffer[bytesReceived] = '\0';
            std::string message(buffer);

            // 过滤空消息和只包含换行的消息
            if (message.find_first_not_of(" \r\n\t") != std::string::npos) {
                handleRTSPMessage(message, session);
            }
        }
        // 忽略其他二进制数据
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

    if (transport.empty()) {
        return RTSPReply::badRequest(request.getCSeq());
    }

    int rtpPort, rtcpPort;
    RTSPSession::TransportMode transportMode;
    int rtpChannelId, rtcpChannelId;

    if (!parseTransport(transport, rtpPort, rtcpPort, transportMode, rtpChannelId, rtcpChannelId)) {
        return RTSPReply::badRequest(request.getCSeq());
    }

    // 设置传输模式
    session->setTransportMode(transportMode);

    if (transportMode == RTSPSession::TCP_TRANSPORT) {
        session->setInterleavedChannels(rtpChannelId, rtcpChannelId);
        // TCP模式下不需要UDP端口
        session->setRTPPort(0);
        session->setRTCPPort(0);
        session->setServerRTPPort(0);
        session->setServerRTCPPort(0);
    } else {
        // 分配服务器端口
        int serverRtpPort = allocateRtpPort();
        int serverRtcpPort = serverRtpPort + 1;

        session->setRTPPort(rtpPort);
        session->setRTCPPort(rtcpPort);
        session->setServerRTPPort(serverRtpPort);
        session->setServerRTCPPort(serverRtcpPort);
    }

    session->setState(RTSPSession::READY);

    // 提取媒体文件名
    std::string uri = request.getUri();

    // 移除可能的 /* 后缀
    size_t controlPos = uri.find("/*");
    if (controlPos != std::string::npos) {
        uri = uri.substr(0, controlPos);
    }

    size_t lastSlash = uri.find_last_of('/');
    std::string filename = (lastSlash != std::string::npos) ? uri.substr(lastSlash + 1) : uri;
    std::string fullMediaPath = mediaDirectory_ + filename;

    session->setMediaFile(fullMediaPath);

    RTSPReply reply = RTSPReply::ok(request.getCSeq(), session->getSessionId());

    // 根据传输模式生成不同的Transport响应头
    std::string transportHeader;
    if (transportMode == RTSPSession::TCP_TRANSPORT) {
        transportHeader = "RTP/AVP/TCP;unicast;interleaved=" + std::to_string(rtpChannelId) + "-" + std::to_string(rtcpChannelId);
    } else {
        transportHeader = "RTP/AVP;unicast;client_port=" + std::to_string(rtpPort) + "-" + std::to_string(rtcpPort) +
                         ";server_port=" + std::to_string(session->getServerRTPPort()) + "-" + std::to_string(session->getServerRTCPPort());
    }

    reply.setHeader("Transport", transportHeader);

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

    // 检查传输模式
    if (session->isTCPMode()) {
        std::cout << "Starting TCP streaming with interleaved channels RTP=" << session->getRTPChannelId()
                 << ", RTCP=" << session->getRTCPChannelId() << std::endl;
        startTCPStreaming(session, mediaFile, rtpHelper);
        return;
    }

    // UDP模式流媒体传输
    std::cout << "Starting UDP streaming..." << std::endl;

    // 创建 UDP socket 用于发送 RTP 包
    int udpSocket = socket(AF_INET, SOCK_DGRAM, 0);
    if (udpSocket < 0) {
        std::cerr << "Failed to create UDP socket: " << strerror(errno) << std::endl;
        return;
    }

    // 绑定到分配的服务器端口
    struct sockaddr_in serverAddr;
    serverAddr.sin_family = AF_INET;
    serverAddr.sin_addr.s_addr = INADDR_ANY;
    serverAddr.sin_port = htons(session->getServerRTPPort());

    if (bind(udpSocket, (struct sockaddr*)&serverAddr, sizeof(serverAddr)) < 0) {
        std::cerr << "Failed to bind to server RTP port " << session->getServerRTPPort()
                  << ": " << strerror(errno) << std::endl;
        close(udpSocket);
        return;
    }

    struct sockaddr_in clientAddr;
    clientAddr.sin_family = AF_INET;
    clientAddr.sin_port = htons(session->getRTPPort());

    int result = inet_pton(AF_INET, session->getClientIP().c_str(), &clientAddr.sin_addr);
    if (result <= 0) {
        std::cerr << "ERROR: Invalid client IP address: " << session->getClientIP() << std::endl;
        return;
    }

    // 验证地址设置
    char addrStr[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &clientAddr.sin_addr, addrStr, INET_ADDRSTRLEN);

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

        // 每100帧显示进度
        if (frameCount % 100 == 0) {
            std::cout << "Sent " << frameCount << " frames..." << std::endl;
        }

        auto rtpPackets = rtpHelper.packetizeH264(frameData, timestamp);

        for (size_t i = 0; i < rtpPackets.size(); i++) {
            const auto& packet = rtpPackets[i];

            ssize_t sent = sendto(udpSocket, packet.data(), packet.size(), 0,
                   (struct sockaddr*)&clientAddr, sizeof(clientAddr));
            if (sent < 0) {
                std::cerr << "ERROR: Failed to send RTP packet: " << strerror(errno) << " (errno=" << errno << ")" << std::endl;
                std::cerr << "Target: " << addrStr << ":" << ntohs(clientAddr.sin_port) << std::endl;
                std::cerr << "Socket fd: " << udpSocket << ", packet size: " << packet.size() << std::endl;
                // 网络不可达或连接被拒绝时，暂停一下再继续
                if (errno == ENETUNREACH || errno == ECONNREFUSED) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
                }
            } else if (sent != static_cast<ssize_t>(packet.size())) {
                std::cerr << "WARNING: Partial send - expected " << packet.size() << " bytes, sent " << sent << " bytes" << std::endl;
            }
        }

        timestamp += timestampIncrement;

        // 控制发送速率 (约25fps)
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
    }

    close(udpSocket);
    std::cout << "Streaming stopped for session: " << session->getSessionId() << std::endl;
}

void RTSPServer::startTCPStreaming(std::shared_ptr<RTSPSession> session, MediaFile& mediaFile, RTPHelper& rtpHelper) {
    int clientSocket = session->getClientSocket();
    int rtpChannelId = session->getRTPChannelId();


    uint32_t timestamp = 0;
    const uint32_t timestampIncrement = 3600; // 90kHz / 25fps
    int frameCount = 0;
    bool sentKeyFrame = false;

    while (session->getState() == RTSPSession::PLAYING) {
        auto frameData = mediaFile.readNextFrame();
        if (frameData.empty()) {
            std::cout << "End of file reached, restarting from beginning..." << std::endl;
            mediaFile.reset();
            timestamp = 0;
            frameCount = 0;
            sentKeyFrame = false;
            continue;
        }

        frameCount++;

        // 检查NAL单元类型
        uint8_t nalType = frameData[0] & 0x1F;
        bool isSPS = (nalType == 7);
        bool isPPS = (nalType == 8);
        bool isIDR = (nalType == 5);
        bool isKeyFrame = isSPS || isPPS || isIDR;

        // 确保首先发送SPS/PPS，然后才发送IDR帧
        if (!sentKeyFrame) {
            // 优先发送SPS/PPS参数集，然后发送IDR帧
            if (!isSPS && !isPPS && !isIDR) {
                continue; // 跳过非关键NAL单元
            }
        }

        if (isKeyFrame) {
            sentKeyFrame = true;
        }

        auto rtpPackets = rtpHelper.packetizeH264(frameData, timestamp);

        for (size_t i = 0; i < rtpPackets.size(); i++) {
            const auto& packet = rtpPackets[i];

            // 创建RTSP interleaved格式：$<channel><length><RTP data>
            std::vector<uint8_t> interleavedFrame;
            interleavedFrame.push_back('$');  // Magic byte
            interleavedFrame.push_back(static_cast<uint8_t>(rtpChannelId));  // Channel ID

            // 添加2字节长度（网络字节序）
            uint16_t packetLen = static_cast<uint16_t>(packet.size());
            interleavedFrame.push_back((packetLen >> 8) & 0xFF);
            interleavedFrame.push_back(packetLen & 0xFF);

            // 添加RTP数据
            interleavedFrame.insert(interleavedFrame.end(), packet.begin(), packet.end());


            // 通过TCP socket发送interleaved frame
            ssize_t sent = send(clientSocket, interleavedFrame.data(), interleavedFrame.size(), 0);
            if (sent < 0) {
                std::cerr << "ERROR: Failed to send TCP RTP packet: " << strerror(errno) << std::endl;
                std::cerr << "Socket: " << clientSocket << ", frame size: " << interleavedFrame.size() << std::endl;
                return;  // 连接断开，退出流媒体
            } else if (sent != static_cast<ssize_t>(interleavedFrame.size())) {
                std::cerr << "WARNING: Partial TCP send - expected " << interleavedFrame.size()
                         << " bytes, sent " << sent << " bytes" << std::endl;
            }
        }

        timestamp += timestampIncrement;

        // 控制发送速率 (约25fps)
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
    }

    std::cout << "TCP streaming stopped for session: " << session->getSessionId() << std::endl;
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
        std::string clientIP = inet_ntoa(addr.sin_addr);
        // 对于远程连接，直接使用检测到的IP
        // 如果是本地回环地址，可能需要特殊处理

        return clientIP;
    }
    return "127.0.0.1";
}

std::string RTSPServer::getServerIP() {
    // 如果配置了公网IP，优先使用配置的IP
    if (!publicIP_.empty()) {
        return publicIP_;
    }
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

bool RTSPServer::parseTransport(const std::string& transport, int& rtpPort, int& rtcpPort,
                               RTSPSession::TransportMode& mode, int& rtpChannelId, int& rtcpChannelId) {

    // 初始化输出参数
    mode = RTSPSession::UDP_TRANSPORT;
    rtpChannelId = 0;
    rtcpChannelId = 1;

    // 检查是否是RTP over TCP模式 (interleaved)
    size_t interleavedPos = transport.find("interleaved=");
    if (interleavedPos != std::string::npos) {
        mode = RTSPSession::TCP_TRANSPORT;

        // 解析 interleaved 通道：interleaved=0-1
        size_t equalPos = interleavedPos + 12; // "interleaved="的长度
        size_t endPos = transport.find_first_of(" ;", equalPos);
        if (endPos == std::string::npos) {
            endPos = transport.length();
        }

        std::string channelStr = transport.substr(equalPos, endPos - equalPos);

        size_t dashPos = channelStr.find('-');
        if (dashPos != std::string::npos) {
            try {
                rtpChannelId = std::stoi(channelStr.substr(0, dashPos));
                rtcpChannelId = std::stoi(channelStr.substr(dashPos + 1));
                // 对于TCP模式，端口不重要，但设置为0表示无效
                rtpPort = 0;
                rtcpPort = 0;
                return true;
            } catch (const std::exception& e) {
                return false;
            }
        } else {
            return false;
        }
    }

    // 处理RTP over UDP模式
    size_t clientPortPos = transport.find("client_port=");
    if (clientPortPos == std::string::npos) {
        return false;
    }

    // 提取client_port=后面的部分
    std::string portStr = transport.substr(clientPortPos + 12);

    // 查找端口范围的分隔符，可能是'-'或者其他字符
    size_t dashPos = portStr.find('-');
    if (dashPos == std::string::npos) {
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

    try {
        rtpPort = std::stoi(rtpPortStr);
        rtcpPort = std::stoi(rtcpPortStr);
        return true;
    } catch (const std::exception& e) {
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
        } else if (nalType == 8) { // PPS
            pps = base64Encode(frameData);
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

int RTSPServer::allocateRtpPort() {
    // 分配一个可用的RTP端口（偶数端口用于RTP，奇数端口用于RTCP）
    int port = currentRtpPort_;
    currentRtpPort_ += 2; // 跳过RTCP端口
    if (currentRtpPort_ >= rtpPortMax_) {
        currentRtpPort_ = rtpPortMin_; // 循环使用端口
    }
    return port;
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