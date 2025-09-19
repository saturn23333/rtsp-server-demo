# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Project Overview

This is a C++20 RTSP server implementation that streams H.264 video files over the network. The server implements the complete RTSP protocol (OPTIONS, DESCRIBE, SETUP, PLAY, TEARDOWN) and uses RTP over UDP for media transmission.

## Development Commands

### Building
```bash
mkdir build && cd build
cmake ..
make
# Or: cmake --build .
```

### Running
```bash
# Default (port 554, current directory for media files)
./rtsp_server_cl

# With options
./rtsp_server_cl -p 8554 -d /path/to/media

# For remote deployment with public IP
./rtsp_server_cl -p 554 -i 120.55.73.181 -d /path/to/media

# Help
./rtsp_server_cl -h
```

### Testing with Clients
```bash
# VLC command line
vlc rtsp://127.0.0.1:554/test.h264

# FFmpeg
ffplay rtsp://127.0.0.1:554/test.h264
```

## Architecture Overview

### Core Components

1. **RTSPServer** - Main server class handling TCP connections and RTSP protocol
   - Manages client sessions and thread pool
   - Handles RTSP commands (OPTIONS, DESCRIBE, SETUP, PLAY, TEARDOWN)
   - Coordinates between RTSP control and RTP streaming

2. **ThreadPool** (header-only) - Manages concurrent client connections
   - Template-based implementation with std::future support
   - Handles up to MAX_CLIENTS (10) simultaneous connections

3. **MediaFile** - H.264 file reader with NAL unit parsing
   - Buffered reading with configurable BUFFER_SIZE
   - Finds NAL unit start codes (0x000001 or 0x00000001)
   - Extracts complete frames for RTP packetization

4. **RTPHelper** - RTP packet creation and H.264 payload formatting
   - Handles both single NAL packets and FU-A fragmentation
   - Manages RTP headers, sequence numbers, and timestamps
   - Fragments large NAL units (>1400 bytes) using FU-A

5. **RTSP Classes** - Protocol handling (RTSPRequest, RTSPReply, RTSPSession)
   - Parses RTSP requests and generates responses
   - Maintains session state (INIT, READY, PLAYING)
   - Handles SDP generation for media description

### Network Architecture

- **Control Path**: TCP sockets for RTSP commands (port 554 default)
- **Data Path**: UDP sockets for RTP streams (dynamic client ports)
- **IP Detection**: getServerIP() method dynamically determines server IP for SDP

### Threading Model

1. Main accept loop runs in thread pool
2. Each client connection handled by dedicated thread
3. Streaming loops run in separate threads per session
4. Thread-safe session management with std::mutex

## Key Technical Details

### H.264 Frame Processing
- MediaFile::readNextFrame() extracts complete NAL units
- Searches for start codes to determine frame boundaries
- Handles file EOF and buffer refilling seamlessly

### RTP Packetization
- Single NAL units (≤1400 bytes): Direct RTP payload
- Large NAL units: FU-A fragmentation with proper headers
- Timestamp calculation: 90kHz clock, 25fps assumption (3600 increment)

### Session Management
- Unique session IDs generated per client
- State tracking: INIT → READY → PLAYING
- Automatic cleanup on client disconnect

## Common Development Patterns

### Error Handling
MediaFile operations include detailed error reporting with strerror(errno):
```cpp
if (!file_.is_open()) {
    std::cerr << "Failed to open file: " << filename_ << " - " << strerror(errno) << std::endl;
    return false;
}
```

### Memory Management
- Smart pointers (std::shared_ptr, std::unique_ptr) throughout
- RAII pattern for resource cleanup
- Vector-based binary data handling

### Multi-threading Safety
- Session map protected by sessionsMutex_
- Atomic boolean for server running state
- Thread pool manages worker lifecycle

## Configuration Notes

### Remote Deployment
- Use `-i <public_ip>` parameter to specify public IP for remote deployment
- getServerIP() prioritizes configured public IP over auto-detection
- SDP responses include correct public IP for NAT environments
- Transport responses include server_port parameters for better NAT traversal
- RTP sockets bind to specific server ports (50000-50099 range) for consistent communication

### Performance Settings
- BUFFER_SIZE: Controls MediaFile reading buffer
- MAX_CLIENTS: Thread pool size limit
- Frame rate: Hardcoded 25fps (40ms intervals)

### Port Configuration
- Default RTSP port 554 requires root privileges
- Use alternative ports (8554) for development
- Client RTP/RTCP ports negotiated via Transport header

## File Dependencies

The project requires these headers in order:
- ThreadPool.h (header-only, included first)
- Standard C++ networking headers (socket.h, netinet/in.h)
- Error handling headers (cerrno, cstring) for MediaFile operations