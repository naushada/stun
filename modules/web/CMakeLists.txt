# A small web server between a browser and the SIP client (modules/web/README.md).
add_executable(web-bridge src/main.cpp)
target_link_libraries(web-bridge PRIVATE framework)
target_compile_options(web-bridge PRIVATE -Wall -Wextra -Werror)

add_test(NAME web-bridge
         COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/test/web_bridge_test.py
                 $<TARGET_FILE:web-bridge> ${CMAKE_CURRENT_SOURCE_DIR}/web)
