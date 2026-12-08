# A small web server between a browser and the SIP client (modules/web/README.md).
add_library(web-enrol STATIC src/enrol.cpp src/wifi.cpp)
target_include_directories(web-enrol PUBLIC src)
target_compile_options(web-enrol PRIVATE -Wall -Wextra -Werror)

add_executable(web-bridge src/main.cpp)
target_link_libraries(web-bridge PRIVATE framework web-enrol)
target_compile_options(web-bridge PRIVATE -Wall -Wextra -Werror)

add_executable(web-enrol-test test/enrol_test.cpp)
target_link_libraries(web-enrol-test PRIVATE web-enrol)
target_compile_options(web-enrol-test PRIVATE -Wall -Wextra -Werror)
add_test(NAME web-enrol COMMAND web-enrol-test)

add_executable(web-wifi-test test/wifi_test.cpp)
target_link_libraries(web-wifi-test PRIVATE web-enrol)
target_compile_options(web-wifi-test PRIVATE -Wall -Wextra -Werror)
add_test(NAME web-wifi COMMAND web-wifi-test)

add_test(NAME web-bridge
         COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/test/web_bridge_test.py
                 $<TARGET_FILE:web-bridge> ${CMAKE_CURRENT_SOURCE_DIR}/web)
