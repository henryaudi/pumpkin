# ---- pump-log: logging (LOG_MODULE_REGISTER, LOG_INF, ...) on top of spdlog ----
add_library(pump-log STATIC
    logger.cpp)
add_library(pump::log ALIAS pump-log)

target_include_directories(pump-log PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(pump-log
    PRIVATE
        pump::stat
        spdlog::spdlog
        pumpkin::warnings)
