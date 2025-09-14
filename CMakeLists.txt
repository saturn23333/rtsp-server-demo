cmake_minimum_required(VERSION 3.22)
project(rtsp_server_cl)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 设置编译器选项
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -Wall -Wextra -O2")

# 查找需要的线程库
find_package(Threads REQUIRED)

# 添加源文件
set(SOURCES
    main.cpp
    RTSPServer.cpp
    RTSP.cpp
    MediaFile.cpp
    RTPHelper.cpp
)

# 添加头文件
set(HEADERS
    RTSPServer.h
    RTSP.h
    MediaFile.h
    RTPHelper.h
    ThreadPool.h
)

# 创建可执行文件
add_executable(rtsp_server_cl ${SOURCES} ${HEADERS})

# 链接线程库
target_link_libraries(rtsp_server_cl ${CMAKE_THREAD_LIBS_INIT})

# 设置安装
install(TARGETS rtsp_server_cl DESTINATION bin)
