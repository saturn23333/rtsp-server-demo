#include "RTSP.h"
#include <sstream>
#include <iostream>
#include <algorithm>
#include <cctype>

// RTSPRequest 实现
RTSPRequest::RTSPRequest() : method_(RTSPMethod::UNKNOWN), version_("RTSP/1.0") {
}

RTSPRequest::~RTSPRequest() {
}

bool RTSPRequest::parse(const std::string& request) {
    headers_.clear();

    std::istringstream iss(request);
    std::string line;

    // 解析请求行
    if (!std::getline(iss, line)) {
        return false;
    }

    // 移除回车符
    if (!line.empty() && line.back() == '\r') {
        line.pop_back();
    }

    std::istringstream lineStream(line);
    std::string methodStr;

    if (!(lineStream >> methodStr >> uri_ >> version_)) {
        return false;
    }

    method_ = parseMethod(methodStr);

    // 解析头部
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }

        if (line.empty()) {
            break; // 空行表示头部结束
        }

        size_t colonPos = line.find(':');
        if (colonPos != std::string::npos) {
            std::string name = line.substr(0, colonPos);
            std::string value = line.substr(colonPos + 1);

            // 去除前后空格
            name.erase(0, name.find_first_not_of(" \t"));
            name.erase(name.find_last_not_of(" \t") + 1);
            value.erase(0, value.find_first_not_of(" \t"));
            value.erase(value.find_last_not_of(" \t") + 1);

            headers_[name] = value;
        }
    }

    return true;
}

std::string RTSPRequest::getHeader(const std::string& name) const {
    auto it = headers_.find(name);
    return (it != headers_.end()) ? it->second : "";
}

int RTSPRequest::getCSeq() const {
    std::string cseq = getHeader("CSeq");
    return cseq.empty() ? 0 : std::stoi(cseq);
}

std::string RTSPRequest::getSessionId() const {
    return getHeader("Session");
}

std::string RTSPRequest::getUserAgent() const {
    return getHeader("User-Agent");
}

RTSPMethod RTSPRequest::parseMethod(const std::string& method) {
    if (method == "OPTIONS") return RTSPMethod::OPTIONS;
    if (method == "DESCRIBE") return RTSPMethod::DESCRIBE;
    if (method == "SETUP") return RTSPMethod::SETUP;
    if (method == "PLAY") return RTSPMethod::PLAY;
    if (method == "PAUSE") return RTSPMethod::PAUSE;
    if (method == "TEARDOWN") return RTSPMethod::TEARDOWN;
    return RTSPMethod::UNKNOWN;
}

// RTSPReply 实现
RTSPReply::RTSPReply() : version_("RTSP/1.0"), statusCode_(200), statusText_("OK") {
}

RTSPReply::~RTSPReply() {
}

void RTSPReply::setStatusCode(int code) {
    statusCode_ = code;
}

void RTSPReply::setStatusText(const std::string& text) {
    statusText_ = text;
}

void RTSPReply::setHeader(const std::string& name, const std::string& value) {
    headers_[name] = value;
}

void RTSPReply::setBody(const std::string& body) {
    body_ = body;
}

std::string RTSPReply::toString() const {
    std::ostringstream oss;

    // 状态行
    oss << version_ << " " << statusCode_ << " " << statusText_ << "\r\n";

    // 头部
    for (const auto& header : headers_) {
        oss << header.first << ": " << header.second << "\r\n";
    }

    // 如果有消息体，添加 Content-Length
    if (!body_.empty()) {
        oss << "Content-Length: " << body_.length() << "\r\n";
    }

    // 空行分隔头部和消息体
    oss << "\r\n";

    // 消息体
    if (!body_.empty()) {
        oss << body_;
    }

    return oss.str();
}

RTSPReply RTSPReply::ok(int cseq, const std::string& sessionId) {
    RTSPReply reply;
    reply.setStatusCode(200);
    reply.setStatusText("OK");
    reply.setHeader("CSeq", std::to_string(cseq));
    if (!sessionId.empty()) {
        reply.setHeader("Session", sessionId);
    }
    return reply;
}

RTSPReply RTSPReply::notFound(int cseq) {
    RTSPReply reply;
    reply.setStatusCode(404);
    reply.setStatusText("Not Found");
    reply.setHeader("CSeq", std::to_string(cseq));
    return reply;
}

RTSPReply RTSPReply::badRequest(int cseq) {
    RTSPReply reply;
    reply.setStatusCode(400);
    reply.setStatusText("Bad Request");
    reply.setHeader("CSeq", std::to_string(cseq));
    return reply;
}

RTSPReply RTSPReply::internalError(int cseq) {
    RTSPReply reply;
    reply.setStatusCode(500);
    reply.setStatusText("Internal Server Error");
    reply.setHeader("CSeq", std::to_string(cseq));
    return reply;
}

// RTSPSession 实现
RTSPSession::RTSPSession(const std::string& sessionId, int clientSocket)
    : sessionId_(sessionId), clientSocket_(clientSocket),
      rtpPort_(0), rtcpPort_(0), serverRtpPort_(0), serverRtcpPort_(0), state_(INIT),
      transportMode_(UDP_TRANSPORT), rtpChannelId_(0), rtcpChannelId_(1) {
}

RTSPSession::~RTSPSession() {
}