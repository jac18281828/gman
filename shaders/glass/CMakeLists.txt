# SPDX-License-Identifier: LGPL-2.1-or-later

gman_add_plugin(gman_glass glass.cpp)
set_target_properties(gman_glass PROPERTIES OUTPUT_NAME "glass")
target_include_directories(gman_glass PRIVATE "${CMAKE_SOURCE_DIR}/libgman")
