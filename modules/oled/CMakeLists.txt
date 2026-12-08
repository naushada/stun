# A small OLED screen with buttons for the softphone (modules/oled/README.md).
add_library(oled-core STATIC src/font.cpp src/frame.cpp src/view.cpp)
target_include_directories(oled-core PUBLIC src)
target_compile_options(oled-core PRIVATE -Wall -Wextra -Werror)

add_executable(oled-ui src/main.cpp src/bridge.cpp src/input.cpp src/output.cpp)
target_link_libraries(oled-ui PRIVATE oled-core)
target_compile_options(oled-ui PRIVATE -Wall -Wextra -Werror)

add_executable(oled-frame-test test/frame_test.cpp)
target_link_libraries(oled-frame-test PRIVATE oled-core)
target_compile_options(oled-frame-test PRIVATE -Wall -Wextra -Werror)
add_test(NAME oled-frame COMMAND oled-frame-test)

add_executable(oled-view-test test/view_test.cpp)
target_link_libraries(oled-view-test PRIVATE oled-core)
target_compile_options(oled-view-test PRIVATE -Wall -Wextra -Werror)
add_test(NAME oled-view COMMAND oled-view-test)

# Not a test: oled-preview DIR writes a PNG of every screen.
add_executable(oled-preview test/preview.cpp)
target_link_libraries(oled-preview PRIVATE oled-core)
target_compile_options(oled-preview PRIVATE -Wall -Wextra -Werror)

add_test(NAME oled-ui
         COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/test/oled_ui_test.py $<TARGET_FILE:oled-ui>)
