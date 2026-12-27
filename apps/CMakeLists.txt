include(GNUInstallDirs)

add_executable(pumpkin-server pumpkin-server/main.cpp)
target_link_libraries(pumpkin-server PRIVATE pump::srv-cms pump::srv-dms pump::app-pdo pumpkin::warnings)
target_include_directories(pumpkin-server PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(pumpkin-server PRIVATE PUMPKIN_VERSION="${PROJECT_VERSION}")

add_executable(pumpkin-cli pumpkin-cli/main.cpp)
target_link_libraries(pumpkin-cli PRIVATE pump::app-api pump::log pump::stat pumpkin::warnings)
target_include_directories(pumpkin-cli PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(pumpkin-cli PRIVATE PUMPKIN_VERSION="${PROJECT_VERSION}")

install(TARGETS pumpkin-server pumpkin-cli RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
