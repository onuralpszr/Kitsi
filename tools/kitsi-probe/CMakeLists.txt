# SPDX-FileCopyrightText: none
# SPDX-License-Identifier: CC0-1.0

add_executable(kitsi-probe main.cpp)

target_link_libraries(kitsi-probe PRIVATE kitsicore)
