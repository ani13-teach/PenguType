cmake_minimum_required(VERSION 3.16)
project(pinyin_personalization_tests LANGUAGES CXX)

# Standalone: no fcitx, libime, parent build or addon test infrastructure.
add_executable(test_personalization
    test_personalization.cpp
    ../../im/pinyin/personalization.cpp)
target_include_directories(test_personalization PRIVATE ../../im/pinyin)
target_compile_features(test_personalization PRIVATE cxx_std_17)
set_target_properties(test_personalization PROPERTIES CXX_EXTENSIONS OFF)
if(MSVC)
    target_compile_options(test_personalization PRIVATE /W4 /WX /utf-8)
else()
    target_compile_options(test_personalization PRIVATE
        -Wall -Wextra -Wpedantic -Werror)
endif()
enable_testing()
add_test(NAME personalization COMMAND test_personalization)
