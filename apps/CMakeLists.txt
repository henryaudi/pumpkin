add_executable(pumpkin-server pumpkin-server/main.cpp)
add_executable(pumpkin-cli pumpkin-cli/main.cpp)
target_link_libraries(pumpkin-cli PRIVATE
    pump::app-api pump::cmn-log pump::cmn-stat pumpkin::warnings)
target_compile_definitions(pumpkin-cli PRIVATE
    PUMPKIN_VERSION="${PROJECT_VERSION}")
target_link_libraries(pumpkin-server PRIVATE pump::srv-cms pump::app-pdo pumpkin::warnings)
