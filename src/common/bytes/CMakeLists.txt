# ---- pump-bytes: little-endian integers (header-only) ----
add_library(pump-bytes INTERFACE)
add_library(pump::bytes ALIAS pump-bytes)

target_include_directories(pump-bytes INTERFACE ${PROJECT_SOURCE_DIR}/src)
