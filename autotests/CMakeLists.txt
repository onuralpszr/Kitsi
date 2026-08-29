# SPDX-FileCopyrightText: none
# SPDX-License-Identifier: CC0-1.0

add_executable(jinglesdptest jinglesdptest.cpp)
target_link_libraries(jinglesdptest PRIVATE kitsicore Qt6::Test)
add_test(NAME jinglesdptest COMMAND jinglesdptest)
ecm_mark_as_test(jinglesdptest)

add_executable(cameraportaltest cameraportaltest.cpp)
target_link_libraries(cameraportaltest PRIVATE kitsicore Qt6::Test)
add_test(NAME cameraportaltest COMMAND cameraportaltest)
ecm_mark_as_test(cameraportaltest)

add_executable(colibrichanneltest colibrichanneltest.cpp)
target_link_libraries(colibrichanneltest PRIVATE kitsicore Qt6::Test)
add_test(NAME colibrichanneltest COMMAND colibrichanneltest)
ecm_mark_as_test(colibrichanneltest)
