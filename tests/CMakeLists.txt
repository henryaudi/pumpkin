include(GoogleTest)
find_package(Threads REQUIRED)

# ---- pump-bytes ----
add_executable(pump-bytes-tests
    common/bytes/byteorderTest.cpp)
target_link_libraries(pump-bytes-tests PRIVATE
    pump::bytes
    pumpkin::warnings
    GTest::gtest_main)
gtest_discover_tests(pump-bytes-tests)

# ---- pump-stat ----
add_executable(pump-stat-tests
    common/stat/statusTest.cpp)
target_link_libraries(pump-stat-tests PRIVATE
    pump::stat
    pumpkin::warnings
    GTest::gtest_main)
gtest_discover_tests(pump-stat-tests)

# ---- pump-log ----
add_executable(pump-log-tests
    common/log/loggerTest.cpp)
target_link_libraries(pump-log-tests PRIVATE
    pump::log
    pump::stat
    pumpkin::warnings
    GTest::gtest_main)
gtest_discover_tests(pump-log-tests)

# ---- pump-app-eng ----
add_executable(pump-app-eng-tests
    applications/pump-app-eng/ENG_KvStoreTest.cpp)
target_link_libraries(pump-app-eng-tests PRIVATE
    pump::app-eng
    pumpkin::warnings
    GTest::gtest_main)
gtest_discover_tests(pump-app-eng-tests)

# ---- pump-srv-pwp ----
add_executable(pump-srv-pwp-tests
    services/pump-srv-pwp/PWP_CodecTest.cpp)
target_link_libraries(pump-srv-pwp-tests PRIVATE
    pump::srv-pwp
    pumpkin::warnings
    GTest::gtest_main)
gtest_discover_tests(pump-srv-pwp-tests)

# ---- pump-mid-pbwp ----
add_executable(pump-mid-pbwp-tests
    middlewares/pump-mid-pbwp/PBWP_CodecTest.cpp)
target_link_libraries(pump-mid-pbwp-tests PRIVATE
    pump::mid-pbwp
    pumpkin::warnings
    GTest::gtest_main)
gtest_discover_tests(pump-mid-pbwp-tests)

# ---- pump-mid-wal ----
add_executable(pump-mid-wal-tests
    middlewares/pump-mid-wal/WAL_CodecTest.cpp)
target_link_libraries(pump-mid-wal-tests PRIVATE
    pump::mid-wal
    pump::bytes
    pump::stat
    pumpkin::warnings
    GTest::gtest_main)
gtest_discover_tests(pump-mid-wal-tests)

# ---- pump-srv-cde ----
add_executable(pump-srv-cde-tests
    services/pump-srv-cde/CDE_DispatcherTest.cpp)
target_link_libraries(pump-srv-cde-tests PRIVATE
    pump::srv-cde
    pumpkin::warnings
    GTest::gtest_main)
gtest_discover_tests(pump-srv-cde-tests)

# ---- pump-srv-net (real TCP on 127.0.0.1) ----
add_executable(pump-srv-net-tests
    services/pump-srv-net/NET_ServerConfigTest.cpp
    services/pump-srv-net/NET_TcpSocketTest.cpp
    services/pump-srv-net/NET_TcpServerTest.cpp
    services/pump-srv-net/NET_TcpClientTest.cpp)
target_link_libraries(pump-srv-net-tests PRIVATE
    pump::srv-net
    pumpkin::warnings
    GTest::gtest_main
    Threads::Threads)
gtest_discover_tests(pump-srv-net-tests)

# ---- pump-srv-cms ----
add_executable(pump-srv-cms-tests
    services/pump-srv-cms/CMS_ManagerTest.cpp)
target_link_libraries(pump-srv-cms-tests PRIVATE
    pump::srv-cms
    pump::srv-dms
    pump::log
    pump::stat
    pumpkin::warnings
    GTest::gtest_main)
gtest_discover_tests(pump-srv-cms-tests)

# ---- pump-srv-dms (real files in a temporary directory) ----
add_executable(pump-srv-dms-tests
    services/pump-srv-dms/DMS_ManagerTest.cpp)
target_link_libraries(pump-srv-dms-tests PRIVATE
    pump::srv-dms
    pump::log
    pump::stat
    pumpkin::warnings
    GTest::gtest_main
    Threads::Threads)
gtest_discover_tests(pump-srv-dms-tests)

# ---- pump-app-pdo (NET + PDO + PWP + CDE over real TCP on 127.0.0.1) ----
add_executable(pump-app-pdo-tests
    applications/pump-app-pdo/PDO_OrchestratorTest.cpp)
target_link_libraries(pump-app-pdo-tests PRIVATE
    pump::app-pdo
    pump::srv-dms
    pump::srv-pwp
    pump::log
    pump::stat
    pumpkin::warnings
    GTest::gtest_main
    Threads::Threads)
gtest_discover_tests(pump-app-pdo-tests)

# ---- pump-app-api (ApiConnection against a real NET + PDO server on 127.0.0.1) ----
# Only the test links PDO: the pump-app-api library itself never does.
add_executable(pump-app-api-tests
    applications/pump-app-api/API_ConnectionTest.cpp)
target_link_libraries(pump-app-api-tests PRIVATE
    pump::app-api
    pump::app-pdo
    pump::log
    pump::stat
    pumpkin::warnings
    GTest::gtest_main
    Threads::Threads)
gtest_discover_tests(pump-app-api-tests)
