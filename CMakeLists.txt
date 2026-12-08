cmake_minimum_required(VERSION 3.20)
project(YLANGCPP VERSION 0.2.0 LANGUAGES C CXX)
include(GNUInstallDirs)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
file(GLOB_RECURSE HLYPP_LIBRARIES CONFIGURE_DEPENDS LIST_DIRECTORIES false
    RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/std/*.hlypp")
list(SORT HLYPP_LIBRARIES)
set(GENERATED_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(EMBEDDED_SOURCE "${GENERATED_DIRECTORY}/embedded_libraries.c")
add_executable(ypp_hlypp_embedder EXCLUDE_FROM_ALL tools/embed_hlypp.c)
target_compile_features(ypp_hlypp_embedder PRIVATE c_std_11)
add_custom_command(
    OUTPUT "${EMBEDDED_SOURCE}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${GENERATED_DIRECTORY}"
    COMMAND "$<TARGET_FILE:ypp_hlypp_embedder>" "${EMBEDDED_SOURCE}" ${HLYPP_LIBRARIES}
    DEPENDS ypp_hlypp_embedder ${HLYPP_LIBRARIES}
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    VERBATIM
    COMMENT "Embedding YPP .hlypp header libraries")
set_source_files_properties("${EMBEDDED_SOURCE}" PROPERTIES GENERATED TRUE)
add_library(ypp_runtime STATIC src/runtime.c src/memory.c src/file_io.c "${EMBEDDED_SOURCE}")
target_include_directories(ypp_runtime PUBLIC src include)
if(NOT WIN32)
    target_link_libraries(ypp_runtime PUBLIC m)
endif()
add_library(ypp_frontend STATIC src/lexer.cpp src/parser.cpp)
target_include_directories(ypp_frontend PUBLIC include)
target_compile_features(ypp_frontend PUBLIC cxx_std_20)
add_custom_target(ypp_runtime_assets DEPENDS "${EMBEDDED_SOURCE}")
add_executable(gypp tools/gypp.cpp)
set_target_properties(gypp PROPERTIES OUTPUT_NAME "gy++")
target_include_directories(gypp PRIVATE include src)
target_link_libraries(gypp PRIVATE ypp_frontend ypp_runtime)
target_compile_definitions(gypp PRIVATE GYPP_RUNTIME_LIBRARY_PATH=\"$<TARGET_FILE:ypp_runtime>\")
target_compile_options(gypp PRIVATE -Wall -Wextra -Wpedantic)
add_executable(ylangpp src/main.cpp)
set_target_properties(ylangpp PROPERTIES OUTPUT_NAME "ylang++")
target_include_directories(ylangpp PRIVATE include src)
target_link_libraries(ylangpp PRIVATE ypp_frontend ypp_runtime ${CMAKE_DL_LIBS})
if(MSVC)
    target_compile_options(ypp_runtime PRIVATE /W4)
    target_compile_options(ypp_frontend PRIVATE /W4 /permissive-)
    target_compile_options(ylangpp PRIVATE /W4 /permissive-)
else()
    target_compile_options(ypp_runtime PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(ypp_frontend PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(ylangpp PRIVATE -Wall -Wextra -Wpedantic)
endif()
if(WIN32)
    set(YPP_USER_RUNTIME_DIR "$ENV{USERPROFILE}/.y++/runtime")
else()
    set(YPP_USER_RUNTIME_DIR "$ENV{HOME}/.y++/runtime")
endif()
add_custom_target(ypp_runtime_user_install ALL
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${YPP_USER_RUNTIME_DIR}"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "$<TARGET_FILE:ypp_runtime>" "${YPP_USER_RUNTIME_DIR}/$<TARGET_FILE_NAME:ypp_runtime>"
    DEPENDS ypp_runtime
    COMMENT "Installing Y++ runtime into the current user's ~/.y++/runtime")

install(TARGETS ylangpp gypp RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(TARGETS ypp_runtime ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}")
install(FILES include/ypp/bridge.h DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/ypp")
install(FILES include/y_module.h DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
