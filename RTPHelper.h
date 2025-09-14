#ifndef RTPHELPER_H
#define RTPHELPER_H

#include <vector>
#include <cstdint>
#include <string>
#include <memory>

// RTP 头部结构
#pragma pack(push, 1)
struct RTPHeader {
    uint8_t version : 2;
    uint8_t padding : 1;
    uint8_t extension : 1;
    uint8_t cc : 4;
    uint8_t marker : 1;
    uint8_t pt : 7;
    uint16_t seq;
    uint32_t timestamp;
    uint32_t ssrc;
};
#pragma pack(pop)

// H.264 FU-A 头部结构
#pragma pack(push, 1)
struct FUIndicator {
    uint8_t type : 5;
    uint8_t nri : 2;
    uint8_t f : 1;
};

struct FUHeader {
    uint8_t type : 5;
    uint8_t r : 1;
    uint8_t e : 1;
    uint8_t s : 1;
};
#pragma pack(pop)

class RTPHelper {
public:
    RTPHelper(uint32_t ssrc = 0x12345678);
    ~RTPHelper();

    // 设置 RTP 参数
    void setSSRC(uint32_t ssrc);
    void setPayloadType(uint8_t pt);

    // 封装 H.264 数据为 RTP 包
    std::vector<std::vector<uint8_t>> packetizeH264(const std::vector<uint8_t>& h264Data, uint32_t timestamp);

    // 获取当前序列号
    uint16_t getSequenceNumber() const;

    // 重置序列号和时间戳
    void reset();

private:
    uint32_t ssrc_;
    uint8_t payloadType_;
    uint16_t sequenceNumber_;

    static const size_t MAX_RTP_PAYLOAD_SIZE = 1400; // 最大 RTP 负载大小

    // 创建 RTP 头部
    std::vector<uint8_t> createRTPHeader(bool marker, uint32_t timestamp);

    // 创建单个 NAL 单元包
    std::vector<uint8_t> createSingleNALPacket(const std::vector<uint8_t>& nalUnit, uint32_t timestamp);

    // 创建分片 NAL 单元包 (FU-A)
    std::vector<std::vector<uint8_t>> createFragmentedNALPackets(const std::vector<uint8_t>& nalUnit, uint32_t timestamp);
};

#endif