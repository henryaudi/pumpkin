# ---- pump-app-api: Pumpkin client API (request -> PWP -> NET transport -> reply) ----
add_library(pump-app-api STATIC
    API_Client.cpp
    API_Connection.cpp)
add_library(pump::app-api ALIAS pump-app-api)

target_include_directories(pump-app-api PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(pump-app-api
    PUBLIC
        pump::srv-net        # ApiConnection takes a NetClientConfig
        pump::srv-pwp        # execute() takes a PwpRequest and a PwpReply
    PRIVATE
        pump::cmn-log
        pump::cmn-stat
        pumpkin::warnings)
