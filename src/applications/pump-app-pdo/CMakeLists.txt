# ---- pump-app-pdo: Pumpkin Data Orchestration (NET bytes -> PWP -> CDE -> PWP -> NET) ----
add_library(pump-app-pdo STATIC
    PDO_Orchestrator.cpp)
add_library(pump::app-pdo ALIAS pump-app-pdo)

target_include_directories(pump-app-pdo PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(pump-app-pdo
    PUBLIC
        pump::app-eng        # PDO_Init takes a KvStore*
        pump::srv-net        # PDO_OnReceive takes a NetConnId_t
        pump::mid-wal        # PDO_OnRecover takes a WAL_Record
    PRIVATE
        pump::srv-dms
        pump::srv-pwp
        pump::srv-cde
        pump::log
        pump::stat
        pumpkin::warnings)
