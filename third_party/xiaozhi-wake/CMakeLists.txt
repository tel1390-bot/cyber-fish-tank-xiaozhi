set(XZ_WAKE_SRCS
    "src/xz_wake.c"
    "src/xz_wake_fbank.c"
    "src/xz_wake_net.c"
    "src/xz_wake_decoder.c"
    "src/xz_wake_vocab.c"
)

if(ESP_PLATFORM)
    idf_component_register(
        SRCS ${XZ_WAKE_SRCS}
        INCLUDE_DIRS "include"
    )
    target_compile_options(${COMPONENT_LIB} PRIVATE -O3)
else()
    cmake_minimum_required(VERSION 3.16)
    project(xiaozhi_wake VERSION 0.2.0 LANGUAGES C)

    add_library(xiaozhi_wake STATIC ${XZ_WAKE_SRCS})
    target_include_directories(xiaozhi_wake PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
    target_compile_features(xiaozhi_wake PUBLIC c_std_99)
    target_compile_options(xiaozhi_wake PRIVATE -O3 -Wall -Wextra -Werror)
    if(UNIX AND NOT APPLE)
        target_link_libraries(xiaozhi_wake PUBLIC m)
    endif()
endif()
