# ---- pump-srv-dms: keeps changes on disk and recovers them at startup ----
find_package(Threads REQUIRED)

add_library(pump-srv-dms STATIC
    DMS_Manager.cpp)
add_library(pump::srv-dms ALIAS pump-srv-dms)

target_include_directories(pump-srv-dms PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(pump-srv-dms
    PUBLIC
        pump::mid-wal        # DMS's handler takes a WAL_Record
    PRIVATE
        pump::bytes
        pump::log
        pump::stat
        pumpkin::warnings
        Threads::Threads)
