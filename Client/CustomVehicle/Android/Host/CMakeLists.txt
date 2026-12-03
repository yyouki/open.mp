cmake_minimum_required(VERSION 3.20)

project(custom_vehicle_android_host_dispatch LANGUAGES CXX)

enable_testing()

add_executable(custom_vehicle_android_rpc_dispatch_tests
    tests/rpc_dispatch_tests.cpp
)

target_compile_features(custom_vehicle_android_rpc_dispatch_tests PRIVATE cxx_std_17)

target_include_directories(custom_vehicle_android_rpc_dispatch_tests PRIVATE
    include
    ../AML/include
)

if(MSVC)
    target_compile_options(custom_vehicle_android_rpc_dispatch_tests PRIVATE /W4 /WX)
else()
    target_compile_options(custom_vehicle_android_rpc_dispatch_tests PRIVATE
        -Wall
        -Wextra
        -Werror
        -pedantic
    )
endif()

add_test(
    NAME custom_vehicle_android_rpc_dispatch
    COMMAND custom_vehicle_android_rpc_dispatch_tests
)
