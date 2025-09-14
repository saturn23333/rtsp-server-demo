# RTSP Server

一个使用 C++ 实现的 RTSP 服务器，支持通过 RTSP 协议传输 H.264 视频流。

## 功能特性

- 实现标准的 RTSP 协议（OPTIONS、DESCRIBE、SETUP、PLAY、TEARDOWN）
- 支持 H.264 视频流传输
- RTP 包封装和发送
- 多客户端连接支持（使用线程池）
- 自动 NAL 单元分片（FU-A）处理
- 支持大文件的流式读取

## 项目结构

```
rtsp_server_cl/
├── main.cpp                # 主程序入口
├── RTSPServer.h/.cpp       # RTSP 服务器主逻辑
├── RTSP.h/.cpp            # RTSP 协议处理（请求/响应/会话）
├── MediaFile.h/.cpp       # H.264 文件读取和帧解析
├── RTPHelper.h/.cpp       # RTP 包封装
├── ThreadPool.h           # 线程池实现
├── CMakeLists.txt         # CMake 构建配置
├── h264.sdp              # SDP 描述文件示例
└── README.md             # 项目说明
```

## 编译

确保系统已安装 CMake 3.22+ 和支持 C++20 的编译器。

```bash
# 创建构建目录
mkdir build
cd build

# 生成 Makefile
cmake ..

# 编译
make

# 或者使用 CMake 直接构建
cmake --build .
```

## 使用方法

### 启动服务器

```bash
# 使用默认设置（端口 554，当前目录为媒体目录）
./rtsp_server_cl

# 指定端口和媒体目录
./rtsp_server_cl -p 8554 -d /path/to/media/files

# 查看帮助
./rtsp_server_cl -h
```

### 命令行选项

- `-p <port>`: 设置 RTSP 服务器端口（默认：554）
- `-d <dir>`: 设置媒体文件目录（默认：./）
- `-h, --help`: 显示帮助信息

### 客户端连接

使用支持 RTSP 的播放器连接：

```
rtsp://127.0.0.1:554/your_video.h264
```

推荐的测试客户端：
- VLC Media Player
- FFmpeg（`ffplay rtsp://127.0.0.1:554/test.h264`）

## 协议支持

### RTSP 方法
- `OPTIONS`: 查询支持的方法
- `DESCRIBE`: 获取媒体描述（SDP）
- `SETUP`: 建立媒体传输会话
- `PLAY`: 开始播放
- `TEARDOWN`: 结束会话

### RTP 负载
- H.264 视频（负载类型 96）
- 支持单个 NAL 单元包
- 支持分片 NAL 单元包（FU-A）

## 架构说明

1. **多线程设计**: 使用线程池处理多个客户端连接
2. **异步 I/O**: 每个客户端连接由独立线程处理
3. **内存管理**: 使用智能指针进行自动内存管理
4. **网络协议**: TCP 用于 RTSP 控制，UDP 用于 RTP 数据传输

## 技术细节

- **H.264 解析**: 通过查找起始码（0x000001 或 0x00000001）分离 NAL 单元
- **RTP 封装**: 实现完整的 RTP 头部和 H.264 负载格式
- **会话管理**: 为每个客户端维护独立的会话状态
- **错误处理**: 完善的错误处理和资源清理

## 注意事项

1. 确保 H.264 文件格式正确（包含起始码）
2. 默认端口 554 需要 root 权限，建议使用其他端口进行测试
3. 服务器假设 25fps 的帧率来计算时间戳

## 许可证

本项目仅供学习和研究使用。