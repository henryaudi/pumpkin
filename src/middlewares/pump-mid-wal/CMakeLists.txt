# ---- pump-mid-wal: write-ahead log record format (no file access) ----
add_library(pump-mid-wal STATIC
    WAL_Codec.cpp)
add_library(pump::mid-wal ALIAS pump-mid-wal)

target_include_directories(pump-mid-wal PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(pump-mid-wal
    PRIVATE
        pump::bytes
        pump::stat
        pumpkin::warnings)
