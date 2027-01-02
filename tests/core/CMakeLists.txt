cmake_minimum_required(VERSION 3.20)
project(door_terminal_core CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Debug)
endif()

include(FetchContent)
# Same version as ESPHome 2026.12
FetchContent_Declare(ArduinoJson
  URL https://github.com/bblanchon/ArduinoJson/archive/refs/tags/v7.4.3.tar.gz
  DOWNLOAD_EXTRACT_TIMESTAMP ON)
FetchContent_MakeAvailable(ArduinoJson)

option(SANITIZE "Build with address and undefined behaviour sanitizers" ON)
set(CORE ${CMAKE_CURRENT_SOURCE_DIR}/../../components/door_terminal)
add_library(core STATIC ${CORE}/core_settings.cpp ${CORE}/core_store.cpp ${CORE}/core_terminal.cpp ${CORE}/core_protocol.cpp
  ${CORE}/core_config.cpp ${CORE}/core_button.cpp ${CORE}/core_keypad.cpp ${CORE}/core_web.cpp)
target_include_directories(core PUBLIC ${CORE})
target_link_libraries(core PUBLIC ArduinoJson)
target_compile_options(core PUBLIC -Wall -Wextra)
if(SANITIZE)
  target_compile_options(core PUBLIC -fsanitize=address,undefined -fno-sanitize-recover=all)
  target_link_options(core PUBLIC -fsanitize=address,undefined)
endif()

add_executable(test_core test_core.cpp)
target_link_libraries(test_core core)
add_executable(door_sim ../../tools/door_sim.cpp)
target_link_libraries(door_sim core)

enable_testing()
add_test(NAME core COMMAND test_core)
