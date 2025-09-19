#ifndef RTSP_H
#define RTSP_H

#include <string>
#include <map>
#include <vector>
#include <memory>

enum class RTSPMethod {
    OPTIONS,
    DESCRIBE,
    SETUP,
    PLAY,
    PAUSE,
    TEARDOWN,
    UNKNOWN
};

// RTSP 请求类
class RTSPRequest {
public:
    RTSPRequest();
    ~RTSPRequest();

    // 解析 RTSP 请求
    bool parse(const std::string& request);

    // 获取请求信息
    RTSPMethod getMethod() const { return method_; }
    const std::string& getUri() const { return uri_; }
    const std::string& getVersion() const { return version_; }
    const std::map<std::string, std::string>& getHeaders() const { return headers_; }

    // 获取特定头部信息
    std::string getHeader(const std::string& name) const;
    int getCSeq() const;
    std::string getSessionId() const;
    std::string getUserAgent() const;

private:
    RTSPMethod method_;
    std::string uri_;
    std::string version_;
    std::map<std::string, std::string> headers_;

    RTSPMethod parseMethod(const std::string& method);
};

// RTSP 响应类
class RTSPReply {
public:
    RTSPReply();
    ~RTSPReply();

    // 设置响应信息
    void setStatusCode(int code);
    void setStatusText(const std::string& text);
    void setHeader(const std::string& name, const std::string& value);
    void setBody(const std::string& body);

    // 构建完整的 RTSP 响应
    std::string toString() const;

    // 常用响应构建
    static RTSPReply ok(int cseq, const std::string& sessionId = "");
    static RTSPReply notFound(int cseq);
    static RTSPReply badRequest(int cseq);
    static RTSPReply internalError(int cseq);

private:
    std::string version_;
    int statusCode_;
    std::string statusText_;
    std::map<std::string, std::string> headers_;
    std::string body_;
};

// RTSP 会话类
class RTSPSession {
public:
    RTSPSession(const std::string& sessionId, int clientSocket);
    ~RTSPSession();

    const std::string& getSessionId() const { return sessionId_; }
    int getClientSocket() const { return clientSocket_; }

    // 传输模式
    enum TransportMode {
        UDP_TRANSPORT,
        TCP_TRANSPORT
    };

    // RTP 相关设置
    void setRTPPort(int port) { rtpPort_ = port; }
    void setRTCPPort(int port) { rtcpPort_ = port; }
    void setClientIP(const std::string& ip) { clientIP_ = ip; }
    void setServerRTPPort(int port) { serverRtpPort_ = port; }
    void setServerRTCPPort(int port) { serverRtcpPort_ = port; }

    // TCP传输相关
    void setTransportMode(TransportMode mode) { transportMode_ = mode; }
    void setInterleavedChannels(int rtpChannel, int rtcpChannel) {
        rtpChannelId_ = rtpChannel;
        rtcpChannelId_ = rtcpChannel;
    }

    int getRTPPort() const { return rtpPort_; }
    int getRTCPPort() const { return rtcpPort_; }
    const std::string& getClientIP() const { return clientIP_; }
    int getServerRTPPort() const { return serverRtpPort_; }
    int getServerRTCPPort() const { return serverRtcpPort_; }

    TransportMode getTransportMode() const { return transportMode_; }
    int getRTPChannelId() const { return rtpChannelId_; }
    int getRTCPChannelId() const { return rtcpChannelId_; }
    bool isTCPMode() const { return transportMode_ == TCP_TRANSPORT; }

    // 会话状态
    enum State {
        INIT,
        READY,
        PLAYING,
        RECORDING
    };

    void setState(State state) { state_ = state; }
    State getState() const { return state_; }

    // 媒体相关
    void setMediaFile(const std::string& filename) { mediaFilename_ = filename; }
    const std::string& getMediaFile() const { return mediaFilename_; }

private:
    std::string sessionId_;
    int clientSocket_;
    int rtpPort_;
    int rtcpPort_;
    int serverRtpPort_;
    int serverRtcpPort_;
    std::string clientIP_;
    State state_;
    std::string mediaFilename_;

    // TCP传输相关
    TransportMode transportMode_;
    int rtpChannelId_;
    int rtcpChannelId_;
};

#endif