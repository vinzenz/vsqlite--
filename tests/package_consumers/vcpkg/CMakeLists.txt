cmake_minimum_required(VERSION 3.21)

project(vsqlitepp_vcpkg_consumer LANGUAGES CXX)

# Consumer for the vcpkg overlay port (packaging/vcpkg), which builds the
# vsqlite++ source tree it is part of. Compiling each public header and the SQL
# function API coverage lives in tests/package_consumers/{install,headers}.

find_package(vsqlitepp CONFIG REQUIRED)

add_executable(vsqlitepp_vcpkg_consumer main.cpp)
target_compile_features(vsqlitepp_vcpkg_consumer PRIVATE cxx_std_20)
target_link_libraries(vsqlitepp_vcpkg_consumer PRIVATE vsqlite::vsqlitepp)
