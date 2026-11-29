add_executable(pumpkin-server pumpkin-server/main.cpp)
target_link_libraries(pumpkin-server PRIVATE pump::srv-cms pump::app-pdo pumpkin::warnings)
