#ifndef RTSPSERVER_H
#define RTSPSERVER_H

#include <string>
#include <map>
#include <memory>
#include <thread>
#include <atomic>
#include <mutex>

#include "ThreadPool.h"
#include "RTSP.h"
#include "MediaFile.h"
#include "RTPHelper.h"

class RTSPServer {
public:
    explicit RTSPServer(int port = 554);
    ~RTSPServer();

    // 服务器控制
    bool start();
    void stop();
    bool isRunning() const;

    // 设置媒体文件目录
    void setMediaDirectory(const std::string& dir);

    // 设置公网IP地址（用于远程部署）
    void setPublicIP(const std::string& publicIP);

private:
    int port_;
    int serverSocket_;
    std::atomic<bool> running_;
    std::unique_ptr<ThreadPool> threadPool_;

    std::string mediaDirectory_;
    std::string publicIP_;  // 公网IP地址
    int rtpPortMin_;        // RTP端口范围最小值
    int rtpPortMax_;        // RTP端口范围最大值
    int currentRtpPort_;    // 当前分配的RTP端口
    std::mutex sessionsMutex_;
    std::map<std::string, std::shared_ptr<RTSPSession>> sessions_;

    // 主监听循环
    void acceptLoop();

    // 处理客户端连接
    void handleClient(int clientSocket);

    // 处理 RTSP 消息
    void handleRTSPMessage(const std::string& message, std::shared_ptr<RTSPSession> session);

    // RTSP 命令处理
    RTSPReply handleOptions(const RTSPRequest& request);
    RTSPReply handleDescribe(const RTSPRequest& request);
    RTSPReply handleSetup(const RTSPRequest& request, std::shared_ptr<RTSPSession> session);
    RTSPReply handlePlay(const RTSPRequest& request, std::shared_ptr<RTSPSession> session);
    RTSPReply handleTeardown(const RTSPRequest& request, std::shared_ptr<RTSPSession> session);

    // 会话管理
    std::shared_ptr<RTSPSession> createSession(int clientSocket);
    std::shared_ptr<RTSPSession> findSession(const std::string& sessionId);
    void removeSession(const std::string& sessionId);

    // 媒体流发送
    void startStreaming(std::shared_ptr<RTSPSession> session);
    void startTCPStreaming(std::shared_ptr<RTSPSession> session, MediaFile& mediaFile, RTPHelper& rtpHelper);
    void streamingLoop(std::shared_ptr<RTSPSession> session);

    // 工具函数
    std::string generateSessionId();
    std::string getClientIP(int socket);
    std::string getServerIP();
    bool parseTransport(const std::string& transport, int& rtpPort, int& rtcpPort,
                        RTSPSession::TransportMode& mode, int& rtpChannelId, int& rtcpChannelId);
    std::string generateSDP(const std::string& filename, const std::string& sps = "", const std::string& pps = "");
    void extractSPSandPPS(MediaFile& mediaFile, std::string& sps, std::string& pps);
    std::string base64Encode(const std::vector<uint8_t>& data);
    int allocateRtpPort();  // 分配RTP端口

    // 网络相关
    bool createServerSocket();
    void closeSocket(int socket);
    bool sendData(int socket, const std::vector<uint8_t>& data);
    bool sendString(int socket, const std::string& data);

    static const int MAX_CLIENTS = 10;
    static const int BUFFER_SIZE = 4096;
};

#endif