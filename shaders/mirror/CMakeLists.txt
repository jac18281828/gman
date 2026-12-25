# SPDX-License-Identifier: LGPL-2.1-or-later

gman_add_plugin(gman_mirror mirror.cpp)
set_target_properties(gman_mirror PROPERTIES OUTPUT_NAME "mirror")
target_include_directories(gman_mirror PRIVATE "${CMAKE_SOURCE_DIR}/libgman")
