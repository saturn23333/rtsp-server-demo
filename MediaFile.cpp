#include "MediaFile.h"
#include <iostream>
#include <algorithm>
#include <cerrno>
#include <cstring>

MediaFile::MediaFile(const std::string& filename)
    : filename_(filename), fileSize_(0), isOpen_(false), bufferPos_(0) {
    buffer_.reserve(BUFFER_SIZE);
}

MediaFile::~MediaFile() {
    close();
}

bool MediaFile::open() {
    if (isOpen_) {
        return true;
    }

    file_.open(filename_, std::ios::binary | std::ios::ate);
    if (!file_.is_open()) {
        std::cerr << "Failed to open file: " << filename_ << " - " << strerror(errno) << std::endl;
        return false;
    }

    fileSize_ = file_.tellg();
    file_.seekg(0, std::ios::beg);
    isOpen_ = true;

    // 初始化缓冲区
    fillBuffer();

    return true;
}

void MediaFile::close() {
    if (file_.is_open()) {
        file_.close();
    }
    isOpen_ = false;
    buffer_.clear();
    bufferPos_ = 0;
}

bool MediaFile::isOpen() const {
    return isOpen_;
}

std::vector<uint8_t> MediaFile::readNextFrame() {
    if (!isOpen_) {
        return {};
    }

    std::vector<uint8_t> frame;
    size_t startPos = bufferPos_;

    // 查找下一个起始码
    if (!findStartCode(buffer_, bufferPos_)) {
        // 如果没有找到起始码，可能需要读取更多数据
        if (file_.eof()) {
            return {};
        }
        fillBuffer();
        if (!findStartCode(buffer_, bufferPos_)) {
            return {};
        }
        startPos = bufferPos_;
    }

    // 跳过当前起始码
    if (bufferPos_ + 3 < buffer_.size() && buffer_[bufferPos_] == 0x00 &&
        buffer_[bufferPos_ + 1] == 0x00 && buffer_[bufferPos_ + 2] == 0x00 &&
        buffer_[bufferPos_ + 3] == 0x01) {
        bufferPos_ += 4;
    } else if (bufferPos_ + 2 < buffer_.size() && buffer_[bufferPos_] == 0x00 &&
               buffer_[bufferPos_ + 1] == 0x00 && buffer_[bufferPos_ + 2] == 0x01) {
        bufferPos_ += 3;
    }

    // 查找下一个起始码来确定帧的结束位置
    size_t frameStart = bufferPos_;
    size_t nextStartPos = bufferPos_;

    while (nextStartPos < buffer_.size()) {
        if (!findStartCode(buffer_, nextStartPos)) {
            // 如果在当前缓冲区中没有找到下一个起始码
            if (file_.eof()) {
                // 文件结束，将剩余数据作为最后一帧
                frame.assign(buffer_.begin() + frameStart, buffer_.end());
                bufferPos_ = buffer_.size();
                return frame;
            } else {
                // 需要读取更多数据
                std::vector<uint8_t> tempFrame(buffer_.begin() + frameStart, buffer_.end());
                fillBuffer();
                if (findStartCode(buffer_, nextStartPos)) {
                    // 在新数据中找到了起始码
                    tempFrame.insert(tempFrame.end(), buffer_.begin(), buffer_.begin() + nextStartPos);
                    frame = tempFrame;
                    bufferPos_ = nextStartPos;
                    return frame;
                }
            }
        } else {
            // 找到了下一个起始码
            frame.assign(buffer_.begin() + frameStart, buffer_.begin() + nextStartPos);
            bufferPos_ = nextStartPos;
            return frame;
        }
    }

    return {};
}

void MediaFile::reset() {
    if (isOpen_) {
        file_.clear();
        file_.seekg(0, std::ios::beg);
        buffer_.clear();
        bufferPos_ = 0;
        fillBuffer();
    }
}

size_t MediaFile::getFileSize() const {
    return fileSize_;
}

bool MediaFile::isEof() const {
    return file_.eof() && bufferPos_ >= buffer_.size();
}

bool MediaFile::findStartCode(std::vector<uint8_t>& buffer, size_t& pos) {
    while (pos + 2 < buffer.size()) {
        if (buffer[pos] == 0x00 && buffer[pos + 1] == 0x00) {
            if (buffer[pos + 2] == 0x01) {
                // 找到 0x000001
                return true;
            } else if (pos + 3 < buffer.size() && buffer[pos + 2] == 0x00 && buffer[pos + 3] == 0x01) {
                // 找到 0x00000001
                return true;
            }
        }
        pos++;
    }
    return false;
}

void MediaFile::fillBuffer() {
    if (!file_.is_open() || file_.eof()) {
        return;
    }

    // 保留未处理的数据
    if (bufferPos_ < buffer_.size()) {
        std::vector<uint8_t> remaining(buffer_.begin() + bufferPos_, buffer_.end());
        buffer_ = remaining;
    } else {
        buffer_.clear();
    }

    bufferPos_ = 0;

    // 读取新数据
    size_t currentSize = buffer_.size();
    buffer_.resize(BUFFER_SIZE);

    file_.read(reinterpret_cast<char*>(buffer_.data() + currentSize), BUFFER_SIZE - currentSize);
    size_t bytesRead = file_.gcount();

    buffer_.resize(currentSize + bytesRead);
}