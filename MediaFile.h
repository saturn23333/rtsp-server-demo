#ifndef MEDIAFILE_H
#define MEDIAFILE_H

#include <string>
#include <vector>
#include <fstream>
#include <memory>

class MediaFile {
public:
    explicit MediaFile(const std::string& filename);
    ~MediaFile();

    bool open();
    void close();
    bool isOpen() const;

    // 读取下一个 H.264 帧
    std::vector<uint8_t> readNextFrame();

    // 重置到文件开头
    void reset();

    // 获取文件大小
    size_t getFileSize() const;

    // 检查是否到达文件末尾
    bool isEof() const;

private:
    std::string filename_;
    std::ifstream file_;
    size_t fileSize_;
    bool isOpen_;

    // 查找 H.264 起始码 (0x000001 或 0x00000001)
    bool findStartCode(std::vector<uint8_t>& buffer, size_t& pos);

    // 读取数据到缓冲区
    void fillBuffer();

    std::vector<uint8_t> buffer_;
    size_t bufferPos_;
    static const size_t BUFFER_SIZE = 65536; // 64KB 缓冲区
};

#endif