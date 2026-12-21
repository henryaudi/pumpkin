# ---- pump-stat: status codes (P_OK, P_E*) shared by every layer ----
add_library(pump-stat STATIC
    status.cpp)
add_library(pump::stat ALIAS pump-stat)

target_include_directories(pump-stat PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(pump-stat PRIVATE pumpkin::warnings)
