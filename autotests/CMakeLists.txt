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

add_executable(camerasourcetest camerasourcetest.cpp)
target_link_libraries(camerasourcetest PRIVATE kitsicore Qt6::Test)
add_test(NAME camerasourcetest COMMAND camerasourcetest)
ecm_mark_as_test(camerasourcetest)

add_executable(mediasessiontest mediasessiontest.cpp)
target_link_libraries(mediasessiontest PRIVATE kitsicore Qt6::Test)
add_test(NAME mediasessiontest COMMAND mediasessiontest)
# The test only needs the pipeline to negotiate, not a real sound card.
set_tests_properties(mediasessiontest PROPERTIES ENVIRONMENT "KITSI_AUDIO_SINK=fakesink")
ecm_mark_as_test(mediasessiontest)
