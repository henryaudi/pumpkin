include(GoogleTest)
find_package(Threads REQUIRED)

# ---- pump-cmn-stat ----
add_executable(pump-cmn-stat-tests
    common/pump-cmn-stat/STAT_StatusTest.cpp)
target_link_libraries(pump-cmn-stat-tests PRIVATE
    pump::cmn-stat
    pumpkin::warnings
    GTest::gtest_main)
gtest_discover_tests(pump-cmn-stat-tests)

# ---- pump-cmn-log ----
add_executable(pump-cmn-log-tests
    common/pump-cmn-log/LOG_LoggerTest.cpp)
target_link_libraries(pump-cmn-log-tests PRIVATE
    pump::cmn-log
    pump::cmn-stat
    pumpkin::warnings
    GTest::gtest_main)
gtest_discover_tests(pump-cmn-log-tests)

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
    pumpkin::warnings
    GTest::gtest_main)
gtest_discover_tests(pump-srv-cms-tests)

# ---- pump-app-pdo (NET + PDO + PWP + CDE over real TCP on 127.0.0.1) ----
add_executable(pump-app-pdo-tests
    applications/pump-app-pdo/PDO_OrchestratorTest.cpp)
target_link_libraries(pump-app-pdo-tests PRIVATE
    pump::app-pdo
    pump::srv-pwp
    pump::cmn-log
    pump::cmn-stat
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
    pump::cmn-log
    pump::cmn-stat
    pumpkin::warnings
    GTest::gtest_main
    Threads::Threads)
gtest_discover_tests(pump-app-api-tests)
