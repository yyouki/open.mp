cmake_minimum_required(VERSION 3.20)

project(custom_vehicle_android_host_provider LANGUAGES CXX)

option(
    CUSTOM_VEHICLE_ANDROID_HOST_BUILD_TESTS
    "Build the Android host provider and dispatcher test executables"
    OFF
)

add_library(custom_vehicle_android_host_provider STATIC
    src/android_host_provider.cpp
)

target_compile_features(custom_vehicle_android_host_provider PUBLIC cxx_std_17)
set_target_properties(custom_vehicle_android_host_provider PROPERTIES
    POSITION_INDEPENDENT_CODE ON
)

target_include_directories(custom_vehicle_android_host_provider PUBLIC
    include
    ../AML/include
)

if(CUSTOM_VEHICLE_ANDROID_HOST_BUILD_TESTS)
    enable_testing()
    find_package(Threads REQUIRED)

    add_executable(custom_vehicle_android_rpc_dispatch_tests
        tests/rpc_dispatch_tests.cpp
    )

    target_compile_features(custom_vehicle_android_rpc_dispatch_tests PRIVATE cxx_std_17)
    target_include_directories(custom_vehicle_android_rpc_dispatch_tests PRIVATE
        include
        ../AML/include
    )

    add_executable(custom_vehicle_android_host_provider_tests
        tests/host_provider_tests.cpp
    )

    target_compile_features(custom_vehicle_android_host_provider_tests PRIVATE cxx_std_17)
    target_include_directories(custom_vehicle_android_host_provider_tests PRIVATE
        include
        ../AML/include
    )
    target_link_libraries(custom_vehicle_android_host_provider_tests PRIVATE
        custom_vehicle_android_host_provider
        Threads::Threads
    )

    if(MSVC)
        target_compile_options(custom_vehicle_android_host_provider PRIVATE /W4 /WX)
        target_compile_options(custom_vehicle_android_rpc_dispatch_tests PRIVATE /W4 /WX)
        target_compile_options(custom_vehicle_android_host_provider_tests PRIVATE /W4 /WX)
    else()
        target_compile_options(custom_vehicle_android_host_provider PRIVATE
            -Wall -Wextra -Werror -pedantic
        )
        target_compile_options(custom_vehicle_android_rpc_dispatch_tests PRIVATE
            -Wall -Wextra -Werror -pedantic
        )
        target_compile_options(custom_vehicle_android_host_provider_tests PRIVATE
            -Wall -Wextra -Werror -pedantic
        )
    endif()

    add_test(
        NAME custom_vehicle_android_rpc_dispatch
        COMMAND custom_vehicle_android_rpc_dispatch_tests
    )

    add_test(
        NAME custom_vehicle_android_host_provider
        COMMAND custom_vehicle_android_host_provider_tests
    )
elseif(MSVC)
    target_compile_options(custom_vehicle_android_host_provider PRIVATE /W4 /WX)
else()
    target_compile_options(custom_vehicle_android_host_provider PRIVATE
        -Wall -Wextra -Werror -pedantic
    )
endif()
