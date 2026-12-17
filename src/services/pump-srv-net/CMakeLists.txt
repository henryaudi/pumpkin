# ---- pump-srv-net: single-threaded TCP server (poll) ----
add_library(pump-srv-net STATIC
    NET_ServerConfig.cpp
    NET_TcpSocket.cpp
    NET_TcpServer.cpp
    NET_TcpClient.cpp)
add_library(pump::srv-net ALIAS pump-srv-net)

target_include_directories(pump-srv-net PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(pump-srv-net
    PRIVATE
        pump::cmn-log
        pump::cmn-stat
        pumpkin::warnings)
