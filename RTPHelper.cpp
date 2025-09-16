#include "RTPHelper.h"
#include <cstring>
#include <arpa/inet.h>

RTPHelper::RTPHelper(uint32_t ssrc)
    : ssrc_(ssrc), payloadType_(96), sequenceNumber_(0) {
}

RTPHelper::~RTPHelper() {
}

void RTPHelper::setSSRC(uint32_t ssrc) {
    ssrc_ = ssrc;
}

void RTPHelper::setPayloadType(uint8_t pt) {
    payloadType_ = pt;
}

std::vector<std::vector<uint8_t>> RTPHelper::packetizeH264(const std::vector<uint8_t>& h264Data, uint32_t timestamp) {
    std::vector<std::vector<uint8_t>> packets;

    if (h264Data.empty()) {
        return packets;
    }

    // 检查 NAL 单元大小
    if (h264Data.size() <= MAX_RTP_PAYLOAD_SIZE - sizeof(RTPHeader)) {
        // 单个 NAL 单元包
        packets.push_back(createSingleNALPacket(h264Data, timestamp));
    } else {
        // 需要分片的 NAL 单元包 (FU-A)
        auto fragmentedPackets = createFragmentedNALPackets(h264Data, timestamp);
        packets.insert(packets.end(), fragmentedPackets.begin(), fragmentedPackets.end());
    }

    return packets;
}

uint16_t RTPHelper::getSequenceNumber() const {
    return sequenceNumber_;
}

void RTPHelper::reset() {
    sequenceNumber_ = 0;
}

std::vector<uint8_t> RTPHelper::createRTPHeader(bool marker, uint32_t timestamp) {
    std::vector<uint8_t> header(12); // RTP头部固定12字节

    // 第1字节: V(2) P(1) X(1) CC(4) = 10000000 (0x80)
    header[0] = 0x80; // version=2, padding=0, extension=0, cc=0

    // 第2字节: M(1) PT(7)
    header[1] = (marker ? 0x80 : 0x00) | (payloadType_ & 0x7F);

    // 第3-4字节: 序列号 (network byte order)
    uint16_t seq = sequenceNumber_++;
    header[2] = (seq >> 8) & 0xFF;
    header[3] = seq & 0xFF;

    // 第5-8字节: 时间戳 (network byte order)
    header[4] = (timestamp >> 24) & 0xFF;
    header[5] = (timestamp >> 16) & 0xFF;
    header[6] = (timestamp >> 8) & 0xFF;
    header[7] = timestamp & 0xFF;

    // 第9-12字节: SSRC (network byte order)
    header[8] = (ssrc_ >> 24) & 0xFF;
    header[9] = (ssrc_ >> 16) & 0xFF;
    header[10] = (ssrc_ >> 8) & 0xFF;
    header[11] = ssrc_ & 0xFF;

    return header;
}

std::vector<uint8_t> RTPHelper::createSingleNALPacket(const std::vector<uint8_t>& nalUnit, uint32_t timestamp) {
    std::vector<uint8_t> packet;

    // 创建 RTP 头部
    auto rtpHeader = createRTPHeader(true, timestamp); // 单个包，设置 marker 位
    packet.insert(packet.end(), rtpHeader.begin(), rtpHeader.end());

    // 添加 NAL 单元数据
    packet.insert(packet.end(), nalUnit.begin(), nalUnit.end());

    return packet;
}

std::vector<std::vector<uint8_t>> RTPHelper::createFragmentedNALPackets(const std::vector<uint8_t>& nalUnit, uint32_t timestamp) {
    std::vector<std::vector<uint8_t>> packets;

    if (nalUnit.empty()) {
        return packets;
    }

    uint8_t nalHeader = nalUnit[0];
    uint8_t nalType = nalHeader & 0x1F;
    uint8_t nalNri = (nalHeader >> 5) & 0x03;

    // FU-A 指示器
    FUIndicator fuIndicator;
    fuIndicator.f = 0;
    fuIndicator.nri = nalNri;
    fuIndicator.type = 28; // FU-A type

    size_t payloadSize = MAX_RTP_PAYLOAD_SIZE - sizeof(RTPHeader) - sizeof(FUIndicator) - sizeof(FUHeader);
    size_t dataOffset = 1; // 跳过原始 NAL 头部
    size_t remainingData = nalUnit.size() - dataOffset;

    bool isFirstFragment = true;

    while (remainingData > 0) {
        std::vector<uint8_t> packet;

        size_t currentPayloadSize = std::min(payloadSize, remainingData);
        bool isLastFragment = (remainingData <= payloadSize);

        // 创建 RTP 头部
        auto rtpHeader = createRTPHeader(isLastFragment, timestamp);
        packet.insert(packet.end(), rtpHeader.begin(), rtpHeader.end());

        // 添加 FU-A 指示器
        packet.push_back(*reinterpret_cast<uint8_t*>(&fuIndicator));

        // 创建 FU-A 头部
        FUHeader fuHeader;
        fuHeader.s = isFirstFragment ? 1 : 0;
        fuHeader.e = isLastFragment ? 1 : 0;
        fuHeader.r = 0;
        fuHeader.type = nalType;

        packet.push_back(*reinterpret_cast<uint8_t*>(&fuHeader));

        // 添加负载数据
        packet.insert(packet.end(),
                     nalUnit.begin() + dataOffset,
                     nalUnit.begin() + dataOffset + currentPayloadSize);

        packets.push_back(packet);

        dataOffset += currentPayloadSize;
        remainingData -= currentPayloadSize;
        isFirstFragment = false;
    }

    return packets;
}