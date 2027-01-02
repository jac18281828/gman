# SPDX-License-Identifier: LGPL-2.1-or-later

# A test that includes a libgman/ header links this instead of adding
# libgman/ to its own include path.
add_library(gman_internal_headers INTERFACE)
target_include_directories(gman_internal_headers INTERFACE
  "${CMAKE_SOURCE_DIR}/libgman")

# The same for a test that includes a private libgmanray/ header.
add_library(gman_ray_internal_headers INTERFACE)
target_include_directories(gman_ray_internal_headers INTERFACE
  "${CMAKE_SOURCE_DIR}/libgmanray")

# GMAN_SOURCE_DIRS as absolute paths, the arguments every source-scanning test
# takes.
list(TRANSFORM GMAN_SOURCE_DIRS PREPEND "${CMAKE_SOURCE_DIR}/"
  OUTPUT_VARIABLE GMAN_SOURCE_PATHS)

# The runtime baseline: exit status, message and image output for a minimal
# scene. See tests/baseline_test.cpp for the full invariant.
add_executable(gman_baseline baseline_test.cpp)
target_link_libraries(gman_baseline PRIVATE gman TIFF::TIFF)

# Run in a scratch directory so the image the RIB names would land there, and
# so the assertion that none appears means something.
set(GMAN_BASELINE_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/baseline-run")
file(MAKE_DIRECTORY "${GMAN_BASELINE_WORKDIR}")

add_test(NAME baseline
  COMMAND gman_baseline $<TARGET_FILE:gman_cli>
                        "${CMAKE_CURRENT_SOURCE_DIR}/rib/sphere_ambient.rib"
  WORKING_DIRECTORY "${GMAN_BASELINE_WORKDIR}")

# gman dlopens lib<renderer>.so by bare name out of the build tree.
set_tests_properties(baseline PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# The RI state machine, through the C API. Replaces the shipped
# tests/basicstate.c, which could not work as written.
add_executable(gman_basicstate basicstate.c)
target_link_libraries(gman_basicstate PRIVATE gman)

# A C program against a C++ library has to be linked by the C++ driver. With
# the plain C driver clang omits the C++ runtimes, which is invisible in a
# normal build (libgman's DT_NEEDED covers libstdc++) but fatal under the
# debug preset: -fsanitize=undefined includes the vptr check, whose runtime
# lives only in the C++ ubsan library, so the link fails on
# __ubsan_vptr_type_cache and __ubsan_handle_dynamic_type_cache_miss.
set_target_properties(gman_basicstate PROPERTIES LINKER_LANGUAGE CXX)

add_test(NAME basicstate
  COMMAND gman_basicstate
  WORKING_DIRECTORY "${CMAKE_BINARY_DIR}")
set_tests_properties(basicstate PROPERTIES
  LABELS integration)

# RiBegin("x.rib") loads libgmanrib.so and writes RIB through GMANASCII;
# RI_NULL still routes to the renderer. See tests/ribwriter.c.
add_executable(gman_ribwriter ribwriter.c)
target_link_libraries(gman_ribwriter PRIVATE gman)
set_target_properties(gman_ribwriter PROPERTIES LINKER_LANGUAGE CXX)
# gman_ribwriter dlopens libgmanrib.so at runtime rather than linking it, so
# nothing else forces the plugin to build before the test does.
add_dependencies(gman_ribwriter gman_rib)

set(GMAN_RIBWRITER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/ribwriter-run")
file(MAKE_DIRECTORY "${GMAN_RIBWRITER_WORKDIR}")

add_test(NAME ribwriter
  COMMAND gman_ribwriter
          "${GMAN_RIBWRITER_WORKDIR}/scene.rib"
          "${CMAKE_CURRENT_SOURCE_DIR}/rib/golden/ribwriter_scene.rib"
  WORKING_DIRECTORY "${CMAKE_BINARY_DIR}")
set_tests_properties(ribwriter PROPERTIES
  LABELS integration
  RESOURCE_LOCK gmanrib_plugin_file)

# Drives RiSurface, RiOption, RiPolygon, RiSphere and RiMakeShadow through
# their ellipsis form (not *V), so each reads its own va_list through the
# same RIB-writer seam as ribwriter above. See tests/capivalist.c.
add_executable(gman_capivalist capivalist.c)
target_link_libraries(gman_capivalist PRIVATE gman)
set_target_properties(gman_capivalist PROPERTIES LINKER_LANGUAGE CXX)
add_dependencies(gman_capivalist gman_rib)

set(GMAN_CAPIVALIST_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/capivalist-run")
file(MAKE_DIRECTORY "${GMAN_CAPIVALIST_WORKDIR}")

add_test(NAME capivalist
  COMMAND gman_capivalist
          "${GMAN_CAPIVALIST_WORKDIR}/scene.rib"
          "${CMAKE_CURRENT_SOURCE_DIR}/rib/golden/capivalist_scene.rib"
  WORKING_DIRECTORY "${CMAKE_BINARY_DIR}")
set_tests_properties(capivalist PROPERTIES
  LABELS integration
  RESOURCE_LOCK gmanrib_plugin_file)

# A failed .rib load leaves no context current. See tests/ribwriterfailure.c,
# which renames libgmanrib.so aside for the run and restores it whether it
# passes or fails. libgmanrib.so is also read by gman_ribwriter and by the
# install test (which cmake --installs it), so every test below that touches
# it carries RESOURCE_LOCK gmanrib_plugin_file, keeping ctest from ever
# running two of them at once -- including two repeats of this test under
# --repeat, which would otherwise race each other's rename.
#
# ribwriterfailure_cleanup is paired to ribwriterfailure through a fixture
# rather than a plain dependency so ctest runs it even if ribwriterfailure
# crashes or times out before its own restore -- the case its own restore
# can't cover. FIXTURES_SETUP here does not mean another test requires the
# fixture; it exists only to give ribwriterfailure a paired
# FIXTURES_CLEANUP test.
add_executable(gman_ribwriterfailure ribwriterfailure.c)
target_link_libraries(gman_ribwriterfailure PRIVATE gman)
set_target_properties(gman_ribwriterfailure PROPERTIES LINKER_LANGUAGE CXX)
add_dependencies(gman_ribwriterfailure gman_rib)

add_test(NAME ribwriterfailure
  COMMAND gman_ribwriterfailure "$<TARGET_FILE:gman_rib>")
set_tests_properties(ribwriterfailure PROPERTIES
  LABELS integration
  RESOURCE_LOCK gmanrib_plugin_file
  FIXTURES_SETUP gmanrib_hidden)

add_test(NAME ribwriterfailure_cleanup
  COMMAND "${CMAKE_COMMAND}" -D "PLUGIN=$<TARGET_FILE:gman_rib>"
          -P "${CMAKE_CURRENT_SOURCE_DIR}/restoreplugin.cmake")
set_tests_properties(ribwriterfailure_cleanup PROPERTIES
  LABELS integration
  RESOURCE_LOCK gmanrib_plugin_file
  FIXTURES_CLEANUP gmanrib_hidden)

# Two RiBegin/RiEnd cycles with a parameterized surface shader, plus process
# exit: the three points where a dlopen'd plugin module, which stays loaded, is
# reached again. See tests/shaderoutlivesrenderer_test.c.
add_executable(gman_shaderoutlivesrenderer shaderoutlivesrenderer_test.c)
target_link_libraries(gman_shaderoutlivesrenderer PRIVATE gman)
# RiBegin(RI_NULL) dlopens the default renderer; RiSurface dlopens plastic.
add_dependencies(gman_shaderoutlivesrenderer gman_zbuffer gman_plastic)

# Same C-against-C++ link requirement as gman_basicstate above.
set_target_properties(gman_shaderoutlivesrenderer PROPERTIES LINKER_LANGUAGE CXX)

add_test(NAME shaderoutlivesrenderer
  COMMAND gman_shaderoutlivesrenderer
  WORKING_DIRECTORY "${CMAKE_BINARY_DIR}")

# RiSurface dlopens libplastic.so by bare name out of the build tree.
set_tests_properties(shaderoutlivesrenderer PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# Test-only surface shader (see its own comment): appends created, destroyed,
# loaded and unloaded to loadablelifetime.log in the working directory, the
# unload record of loadablelifetime and loadableteardown.
gman_add_plugin(gman_lifetimeprobe loadablelifetime_test_plugin.cpp)
set_target_properties(gman_lifetimeprobe PROPERTIES OUTPUT_NAME "lifetimeprobe")

# A plugin module closes after its last user, and once: two loads share a
# module, the loader cache keeps it open after both drop, and it closes when
# the last load is destroyed. See tests/loadablelifetime_test.cpp.
set(GMAN_LOADABLELIFETIME_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/loadablelifetime-run")
file(MAKE_DIRECTORY "${GMAN_LOADABLELIFETIME_WORKDIR}")

add_executable(gman_loadablelifetime loadablelifetime_test.cpp)
target_link_libraries(gman_loadablelifetime PRIVATE gman gman_internal_headers)
add_dependencies(gman_loadablelifetime gman_lifetimeprobe)

add_test(NAME loadablelifetime
  COMMAND gman_loadablelifetime
  WORKING_DIRECTORY "${GMAN_LOADABLELIFETIME_WORKDIR}")
set_tests_properties(loadablelifetime PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# A shader, an indirect pass and a RIB writer context outlive the loader
# cache and die at process exit. See tests/loadableteardown_test.cpp, which
# loads libgmanrib.so and so carries the same lock as ribwriter.
set(GMAN_LOADABLETEARDOWN_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/loadableteardown-run")
file(MAKE_DIRECTORY "${GMAN_LOADABLETEARDOWN_WORKDIR}")

add_executable(gman_loadableteardown loadableteardown_test.cpp)
target_link_libraries(gman_loadableteardown PRIVATE gman gman_ray)
add_dependencies(gman_loadableteardown gman_lifetimeprobe gman_constantindirect gman_rib)

add_test(NAME loadableteardown
  COMMAND gman_loadableteardown
  WORKING_DIRECTORY "${GMAN_LOADABLETEARDOWN_WORKDIR}")
set_tests_properties(loadableteardown PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration
  RESOURCE_LOCK gmanrib_plugin_file)

# gman::Unload as the Destroy of a gman::Owned, in-process and with no plugin.
# The destroy function runs, then the module is released. An Unload with no
# destroy function deletes the object. After a reset the module is released with
# the owner. See tests/unload_test.cpp.
add_executable(gman_unload unload_test.cpp)
target_link_libraries(gman_unload PRIVATE gman)

add_test(NAME unload COMMAND gman_unload)
set_tests_properties(unload PROPERTIES
  LABELS unit)

# GMANParameterList's own contract, in-process: default/moved-from/copy
# lifetime and the codes a malformed construction throws. See
# tests/paramlist_test.cpp.
add_executable(gman_paramlist paramlist_test.cpp)
target_link_libraries(gman_paramlist PRIVATE gman)

add_test(NAME paramlist COMMAND gman_paramlist)
set_tests_properties(paramlist PROPERTIES
  LABELS unit)

# The counts that size a parameter list: allocSize and the constructors reject
# a negative count and one RtInt cannot hold. See
# tests/parametercountbounds_test.cpp.
add_executable(gman_parametercountbounds parametercountbounds_test.cpp)
target_link_libraries(gman_parametercountbounds PRIVATE gman)

add_test(NAME parametercountbounds COMMAND gman_parametercountbounds)
set_tests_properties(parametercountbounds PROPERTIES
  LABELS integration)

# A shader reads a declared or inline parameter by name from a list built on
# a dictionary of its own, and each accessor answers only its own type and
# length. See tests/shaderparameters_test.cpp.
add_executable(gman_shaderparameters shaderparameters_test.cpp)
target_link_libraries(gman_shaderparameters PRIVATE gman)

add_test(NAME shaderparameters COMMAND gman_shaderparameters)
set_tests_properties(shaderparameters PROPERTIES
  LABELS unit)

# GMANColor's and GMANAlpha's construction from three samples and const
# arithmetic operators. See tests/color_test.cpp.
add_executable(gman_color color_test.cpp)
target_link_libraries(gman_color PRIVATE gman)

add_test(NAME color COMMAND gman_color)
set_tests_properties(color PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# GMANBBox's two-point constructor and its getMin()/getMax() accessors.
# See tests/bbox_test.cpp.
add_executable(gman_bbox bbox_test.cpp)
target_link_libraries(gman_bbox PRIVATE gman)

add_test(NAME bbox COMMAND gman_bbox)
set_tests_properties(bbox PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# gman::boundingBoxExtent, gman::floatArray, gman::polygonTexCoords and
# gman::newellNormal, as gmanpolygon.h declares them. See
# tests/polygonhelpers_test.cpp.
add_executable(gman_polygonhelpers polygonhelpers_test.cpp)
target_link_libraries(gman_polygonhelpers PRIVATE gman)

add_test(NAME polygonhelpers COMMAND gman_polygonhelpers)
set_tests_properties(polygonhelpers PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# GMANDictionary::getTypeSize's default: arm reports an unknown token type
# truthfully. See tests/dictionaryerror_test.cpp.
add_executable(gman_dictionaryerror dictionaryerror_test.cpp)
target_link_libraries(gman_dictionaryerror PRIVATE gman)

add_test(NAME dictionaryerror COMMAND gman_dictionaryerror)
set_tests_properties(dictionaryerror PROPERTIES
  LABELS integration)

# GMANDictionary's token table: the standard tokens, addToken's numbering and
# deduplication, getTokenId's lookup and inline declarations, and
# GMANTokenEntry. See tests/dictionary_test.cpp.
add_executable(gman_dictionary dictionary_test.cpp)
target_link_libraries(gman_dictionary PRIVATE gman)

add_test(NAME dictionary COMMAND gman_dictionary)
set_tests_properties(dictionary PROPERTIES
  LABELS unit)

# A redeclaration rebinds the name to the declaration it names. See
# tests/dictionaryredeclare_test.cpp.
add_executable(gman_dictionaryredeclare dictionaryredeclare_test.cpp)
target_link_libraries(gman_dictionaryredeclare PRIVATE gman)

add_test(NAME dictionaryredeclare COMMAND gman_dictionaryredeclare)
set_tests_properties(dictionaryredeclare PROPERTIES
  LABELS unit)

# Pins RIE_NOTSTARTED's and RiDeclare's RIE_SYNTAX messages through
# RiErrorHandler.
add_executable(gman_diagnostics diagnostics_test.cpp)
target_link_libraries(gman_diagnostics PRIVATE gman)

add_test(NAME diagnostics
  COMMAND gman_diagnostics
  WORKING_DIRECTORY "${CMAKE_BINARY_DIR}")
set_tests_properties(diagnostics PROPERTIES
  LABELS integration)

# RiTransformPoints with no active context returns NULL and reports
# RIE_NOTSTARTED instead of throwing through the C API. See
# tests/transformpointsnull_test.cpp.
add_executable(gman_transformpointsnull transformpointsnull_test.cpp)
target_link_libraries(gman_transformpointsnull PRIVATE gman)

add_test(NAME transformpointsnull COMMAND gman_transformpointsnull)
set_tests_properties(transformpointsnull PROPERTIES
  LABELS unit)

# RiErrorPrint writes through gmanlog at the level its severity maps to
# instead of straight to std::cout. See tests/errorprintlog_test.cpp.
add_executable(gman_errorprintlog errorprintlog_test.cpp)
target_link_libraries(gman_errorprintlog PRIVATE gman)

add_test(NAME errorprintlog
  COMMAND gman_errorprintlog
  WORKING_DIRECTORY "${CMAKE_BINARY_DIR}")
set_tests_properties(errorprintlog PROPERTIES
  LABELS integration)

# RiMotionBegin with a negative count reports RIE_BUG, prefixed with the
# request name, and returns instead of throwing through the C API. See
# tests/motionbeginerror_test.cpp.
add_executable(gman_motionbeginerror motionbeginerror_test.cpp)
target_link_libraries(gman_motionbeginerror PRIVATE gman)

add_test(NAME motionbeginerror COMMAND gman_motionbeginerror)
set_tests_properties(motionbeginerror PROPERTIES
  LABELS unit)

# A world block with no display output (no Display, or one naming
# "framebuffer") reports RIE_ILLSTATE at RiWorldEnd, since RiWorldBegin
# builds no output for it. See tests/worldnodisplay_test.cpp.
add_executable(gman_worldnodisplay worldnodisplay_test.cpp)
target_link_libraries(gman_worldnodisplay PRIVATE gman)
add_dependencies(gman_worldnodisplay gman_zbuffer)

add_test(NAME worldnodisplay_zbuffer
  COMMAND gman_worldnodisplay gmanzbuffer
  WORKING_DIRECTORY "${CMAKE_BINARY_DIR}")
set_tests_properties(worldnodisplay_zbuffer PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

if(GMAN_BUILD_RAYTRACER)
  add_dependencies(gman_worldnodisplay gman_raytracer)

  add_test(NAME worldnodisplay_raytracer
    COMMAND gman_worldnodisplay gmanraytracer
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}")
  set_tests_properties(worldnodisplay_raytracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# GMANRenderManImpl's renderer, viewingSystem and output own nothing, and its
# borrowed primitiveFactory points nowhere, from construction; RiEnd leaves
# them so. See tests/rendermanpointers_test.cpp.
add_executable(gman_rendermanpointers rendermanpointers_test.cpp)
target_link_libraries(gman_rendermanpointers PRIVATE gman gman_internal_headers)
add_dependencies(gman_rendermanpointers gman_zbuffer)

add_test(NAME rendermanpointers
  COMMAND gman_rendermanpointers
  WORKING_DIRECTORY "${CMAKE_BINARY_DIR}")
set_tests_properties(rendermanpointers PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# RiWorldEnd rejects a display mode it does not know and closes the world on
# the error. See tests/invaliddisplaymode_test.cpp.
add_executable(gman_invaliddisplaymode invaliddisplaymode_test.cpp)
target_link_libraries(gman_invaliddisplaymode PRIVATE gman gman_internal_headers)
add_dependencies(gman_invaliddisplaymode gman_zbuffer)

add_test(NAME invaliddisplaymode
  COMMAND gman_invaliddisplaymode
  WORKING_DIRECTORY "${CMAKE_BINARY_DIR}")
set_tests_properties(invaliddisplaymode PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# RiWorldBegin refuses a Display whose mode needs depth ("z", "az", "rgbaz")
# with RIE_UNIMPLEMENT, leaves the world without an output and writes no file;
# an "rgba" frame on the same scene writes its file. See
# tests/depthdisplaymode_test.cpp. Runs in a directory of its own, so its
# no-file checks read a clean one.
add_executable(gman_depthdisplaymode depthdisplaymode_test.cpp)
target_link_libraries(gman_depthdisplaymode PRIVATE gman gman_internal_headers)
add_dependencies(gman_depthdisplaymode gman_zbuffer)

set(GMAN_DEPTHDISPLAYMODE_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/depthdisplaymode-run")
file(MAKE_DIRECTORY "${GMAN_DEPTHDISPLAYMODE_WORKDIR}")

add_test(NAME depthdisplaymode
  COMMAND gman_depthdisplaymode
  WORKING_DIRECTORY "${GMAN_DEPTHDISPLAYMODE_WORKDIR}")
set_tests_properties(depthdisplaymode PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# gman::displayChannels names the samples of a pixel's four that each display
# mode writes and refuses "z", "az" and "rgbaz" with RIE_UNIMPLEMENT. Pure
# unit test, no I/O. See tests/displaychannels_test.cpp.
add_executable(gman_displaychannels displaychannels_test.cpp)
target_link_libraries(gman_displaychannels PRIVATE gman)
add_test(NAME displaychannels COMMAND gman_displaychannels)
set_tests_properties(displaychannels PROPERTIES
  LABELS unit)

# After a RiBegin whose renderer fails to load, the first request that needs
# one raises RIE_NOTSTARTED once and later requests return quietly. See
# tests/failedbegin_test.cpp.
add_executable(gman_failedbegin failedbegin_test.cpp)
target_link_libraries(gman_failedbegin PRIVATE gman gman_internal_headers)
add_dependencies(gman_failedbegin gman_zbuffer)

add_test(NAME failedbegin
  COMMAND gman_failedbegin
  WORKING_DIRECTORY "${CMAKE_BINARY_DIR}")
set_tests_properties(failedbegin PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# A C API RiBegin whose context fails to start leaves no context current and
# frees the context, so later requests raise RIE_NOTSTARTED. The current
# context is process-wide, so the test is its own executable. See
# tests/failedbegincapi_test.cpp.
add_executable(gman_failedbegincapi failedbegincapi_test.cpp)
target_link_libraries(gman_failedbegincapi PRIVATE gman)
add_dependencies(gman_failedbegincapi gman_zbuffer gman_rib)

add_test(NAME failedbegincapi
  COMMAND gman_failedbegincapi
  WORKING_DIRECTORY "${CMAKE_BINARY_DIR}")
set_tests_properties(failedbegincapi PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration
  RESOURCE_LOCK gmanrib_plugin_file)

# RIB dialect coverage. Each spawns the real gman binary, which dlopens
# its renderer by bare name, so each needs the same library path as the
# baseline test above.
set(GMAN_PHASE2_ENV
  "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}")

add_executable(gman_ribdialect ribdialect_test.cpp)
target_link_libraries(gman_ribdialect PRIVATE gman)

set(GMAN_RIBDIALECT_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/ribdialect-run")
file(MAKE_DIRECTORY "${GMAN_RIBDIALECT_WORKDIR}")

add_test(NAME ribdialect
  COMMAND gman_ribdialect $<TARGET_FILE:gman_cli>
                          "${CMAKE_CURRENT_SOURCE_DIR}/rib"
  WORKING_DIRECTORY "${GMAN_RIBDIALECT_WORKDIR}")
set_tests_properties(ribdialect PROPERTIES
  ENVIRONMENT "${GMAN_PHASE2_ENV}"
  LABELS integration)

add_executable(gman_ribdialectcorpus ribdialectcorpus_test.cpp)
target_link_libraries(gman_ribdialectcorpus PRIVATE gman)

set(GMAN_RIBDIALECTCORPUS_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/ribdialectcorpus-run")
file(MAKE_DIRECTORY "${GMAN_RIBDIALECTCORPUS_WORKDIR}")

add_test(NAME ribdialectcorpus
  COMMAND gman_ribdialectcorpus $<TARGET_FILE:gman_cli>
                                "${CMAKE_CURRENT_SOURCE_DIR}/rib"
  WORKING_DIRECTORY "${GMAN_RIBDIALECTCORPUS_WORKDIR}")
set_tests_properties(ribdialectcorpus PROPERTIES
  ENVIRONMENT "${GMAN_PHASE2_ENV}"
  LABELS integration)

add_executable(gman_readarchive readarchive_test.cpp)
target_link_libraries(gman_readarchive PRIVATE gman)

set(GMAN_READARCHIVE_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/readarchive-run")
file(MAKE_DIRECTORY "${GMAN_READARCHIVE_WORKDIR}")

add_test(NAME readarchive
  COMMAND gman_readarchive $<TARGET_FILE:gman_cli>
                           "${CMAKE_CURRENT_SOURCE_DIR}/rib/archive"
  WORKING_DIRECTORY "${GMAN_READARCHIVE_WORKDIR}")
set_tests_properties(readarchive PROPERTIES
  ENVIRONMENT "${GMAN_PHASE2_ENV}"
  LABELS integration)

add_executable(gman_gzip gzip_test.cpp)
target_link_libraries(gman_gzip PRIVATE gman)

set(GMAN_GZIP_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/gzip-run")
file(MAKE_DIRECTORY "${GMAN_GZIP_WORKDIR}")

add_test(NAME gzip
  COMMAND gman_gzip $<TARGET_FILE:gman_cli>
                    "${CMAKE_CURRENT_SOURCE_DIR}/rib/gzip"
                    "${GMAN_GZIP_WORKDIR}/scratch"
  WORKING_DIRECTORY "${GMAN_GZIP_WORKDIR}")
set_tests_properties(gzip PROPERTIES
  ENVIRONMENT "${GMAN_PHASE2_ENV}"
  LABELS integration)

add_executable(gman_scenesource scenesource_test.cpp)
target_link_libraries(gman_scenesource PRIVATE gman)

set(GMAN_SCENESOURCE_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/scenesource-run")
file(MAKE_DIRECTORY "${GMAN_SCENESOURCE_WORKDIR}")

add_test(NAME scenesource
  COMMAND gman_scenesource $<TARGET_FILE:gman_cli>
  WORKING_DIRECTORY "${GMAN_SCENESOURCE_WORKDIR}")
set_tests_properties(scenesource PROPERTIES
  ENVIRONMENT "${GMAN_PHASE2_ENV}"
  LABELS integration)

add_executable(gman_logfilename logfilename_test.cpp)
target_link_libraries(gman_logfilename PRIVATE gman)

set(GMAN_LOGFILENAME_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/logfilename-run")
file(MAKE_DIRECTORY "${GMAN_LOGFILENAME_WORKDIR}")

add_test(NAME logfilename
  COMMAND gman_logfilename $<TARGET_FILE:gman_cli>
                           "${CMAKE_CURRENT_SOURCE_DIR}/rib/sphere.rib"
                           "${GMAN_LOGFILENAME_WORKDIR}/scratch"
  WORKING_DIRECTORY "${GMAN_LOGFILENAME_WORKDIR}")
set_tests_properties(logfilename PROPERTIES
  ENVIRONMENT "${GMAN_PHASE2_ENV}"
  LABELS integration)

add_executable(gman_rflag rflag_test.cpp)
target_link_libraries(gman_rflag PRIVATE gman)

set(GMAN_RFLAG_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/rflag-run")
file(MAKE_DIRECTORY "${GMAN_RFLAG_WORKDIR}")

add_test(NAME rflag
  COMMAND gman_rflag $<TARGET_FILE:gman_cli>
                     "${CMAKE_CURRENT_SOURCE_DIR}/rib/sphere.rib"
  WORKING_DIRECTORY "${GMAN_RFLAG_WORKDIR}")
set_tests_properties(rflag PROPERTIES
  ENVIRONMENT "${GMAN_PHASE2_ENV}"
  LABELS integration)

add_executable(gman_failedbegincli failedbegincli_test.cpp)
target_link_libraries(gman_failedbegincli PRIVATE gman)

set(GMAN_FAILEDBEGINCLI_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/failedbegincli-run")
file(MAKE_DIRECTORY "${GMAN_FAILEDBEGINCLI_WORKDIR}")

add_test(NAME failedbegincli
  COMMAND gman_failedbegincli $<TARGET_FILE:gman_cli>
                              "${CMAKE_CURRENT_SOURCE_DIR}/rib/sphere.rib"
  WORKING_DIRECTORY "${GMAN_FAILEDBEGINCLI_WORKDIR}")
set_tests_properties(failedbegincli PROPERTIES
  ENVIRONMENT "${GMAN_PHASE2_ENV}"
  LABELS integration)

add_executable(gman_unknownflag unknownflag_test.cpp)
target_link_libraries(gman_unknownflag PRIVATE gman)

set(GMAN_UNKNOWNFLAG_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/unknownflag-run")
file(MAKE_DIRECTORY "${GMAN_UNKNOWNFLAG_WORKDIR}")

add_test(NAME unknownflag
  COMMAND gman_unknownflag $<TARGET_FILE:gman_cli>
                           "${CMAKE_CURRENT_SOURCE_DIR}/rib/sphere.rib"
  WORKING_DIRECTORY "${GMAN_UNKNOWNFLAG_WORKDIR}")
set_tests_properties(unknownflag PROPERTIES
  ENVIRONMENT "${GMAN_PHASE2_ENV}"
  LABELS integration)

add_executable(gman_facevarying facevarying_test.cpp)
target_link_libraries(gman_facevarying PRIVATE gman)

add_test(NAME facevarying COMMAND gman_facevarying)
set_tests_properties(facevarying PROPERTIES
  LABELS unit)

add_executable(gman_bitmap bitmap_test.cpp)
target_link_libraries(gman_bitmap PRIVATE gman)

add_test(NAME bitmap COMMAND gman_bitmap)
set_tests_properties(bitmap PROPERTIES
  LABELS unit)

add_executable(gman_inlineparsewordbound inlineparsewordbound_test.cpp)
target_link_libraries(gman_inlineparsewordbound PRIVATE gman gman_internal_headers)

add_test(NAME inlineparsewordbound COMMAND gman_inlineparsewordbound)
set_tests_properties(inlineparsewordbound PROPERTIES
  LABELS unit)

# An inline declaration's class and type words match without regard to ASCII
# case. See tests/inlineparsecase_test.cpp.
add_executable(gman_inlineparsecase inlineparsecase_test.cpp)
target_link_libraries(gman_inlineparsecase PRIVATE gman gman_internal_headers)

add_test(NAME inlineparsecase COMMAND gman_inlineparsecase)
set_tests_properties(inlineparsecase PROPERTIES
  LABELS unit)

# The size of a declared array: a plain run of positive digits within RtInt.
# See tests/inlineparsesize_test.cpp.
add_executable(gman_inlineparsesize inlineparsesize_test.cpp)
target_link_libraries(gman_inlineparsesize PRIVATE gman gman_internal_headers)

add_test(NAME inlineparsesize COMMAND gman_inlineparsesize)
set_tests_properties(inlineparsesize PROPERTIES
  LABELS unit)

# The object -> world -> camera -> screen -> NDC -> raster chain.
add_executable(gman_matrix4 gmanmatrix4_test.cpp)
target_link_libraries(gman_matrix4 PRIVATE gman)
add_test(NAME matrix4 COMMAND gman_matrix4)
set_tests_properties(matrix4 PROPERTIES
  LABELS unit)

add_executable(gman_matrixscalarmultiply matrixscalarmultiply_test.cpp)
target_link_libraries(gman_matrixscalarmultiply PRIVATE gman)
add_test(NAME matrixscalarmultiply COMMAND gman_matrixscalarmultiply)
set_tests_properties(matrixscalarmultiply PROPERTIES
  LABELS unit)

add_executable(gman_transformcopy transformcopy_test.cpp)
target_link_libraries(gman_transformcopy PRIVATE gman)
add_test(NAME transformcopy COMMAND gman_transformcopy)
set_tests_properties(transformcopy PROPERTIES
  LABELS unit)

add_executable(gman_geometrytemplates geometrytemplates_test.cpp)
target_link_libraries(gman_geometrytemplates PRIVATE gman)
add_test(NAME geometrytemplates COMMAND gman_geometrytemplates)
set_tests_properties(geometrytemplates PROPERTIES
  LABELS unit)

add_executable(gman_vectortemplate vectortemplate_test.cpp)
target_link_libraries(gman_vectortemplate PRIVATE gman)
add_test(NAME vectortemplate COMMAND gman_vectortemplate)
set_tests_properties(vectortemplate PROPERTIES
  LABELS unit)

add_executable(gman_geometryvalues geometryvalues_test.cpp)
target_link_libraries(gman_geometryvalues PRIVATE gman)
add_test(NAME geometryvalues COMMAND gman_geometryvalues)
set_tests_properties(geometryvalues PROPERTIES
  LABELS unit)

add_executable(gman_pointtemplate pointtemplate_test.cpp)
target_link_libraries(gman_pointtemplate PRIVATE gman)
add_test(NAME pointtemplate COMMAND gman_pointtemplate)
set_tests_properties(pointtemplate PROPERTIES
  LABELS unit)

add_executable(gman_pointfromhpoint_pin pointfromhpoint_pin_test.cpp)
target_link_libraries(gman_pointfromhpoint_pin PRIVATE gman)
add_test(NAME pointfromhpoint_pin COMMAND gman_pointfromhpoint_pin)
set_tests_properties(pointfromhpoint_pin PROPERTIES
  LABELS unit)

add_executable(gman_normaltemplate normaltemplate_test.cpp)
target_link_libraries(gman_normaltemplate PRIVATE gman)
add_test(NAME normaltemplate COMMAND gman_normaltemplate)
set_tests_properties(normaltemplate PROPERTIES
  LABELS unit)

add_executable(gman_hpointtemplate hpointtemplate_test.cpp)
target_link_libraries(gman_hpointtemplate PRIVATE gman)
add_test(NAME hpointtemplate COMMAND gman_hpointtemplate)
set_tests_properties(hpointtemplate PROPERTIES
  LABELS unit)

add_executable(gman_hpointadd_pin hpointadd_pin_test.cpp)
target_link_libraries(gman_hpointadd_pin PRIVATE gman)
add_test(NAME hpointadd_pin COMMAND gman_hpointadd_pin)
set_tests_properties(hpointadd_pin PROPERTIES
  LABELS unit)

add_executable(gman_hpointscale_pin hpointscale_pin_test.cpp)
target_link_libraries(gman_hpointscale_pin PRIVATE gman)
add_test(NAME hpointscale_pin COMMAND gman_hpointscale_pin)
set_tests_properties(hpointscale_pin PROPERTIES
  LABELS unit)

add_executable(gman_vector4template vector4template_test.cpp)
target_link_libraries(gman_vector4template PRIVATE gman)
add_test(NAME vector4template COMMAND gman_vector4template)
set_tests_properties(vector4template PROPERTIES
  LABELS unit)

# A default Vector4 has w of 0, as x, y and z are 0.
add_executable(gman_vector4default vector4default_test.cpp)
target_link_libraries(gman_vector4default PRIVATE gman)
add_test(NAME vector4default COMMAND gman_vector4default)
set_tests_properties(vector4default PROPERTIES
  LABELS unit)

add_executable(gman_normalizescale normalizescale_test.cpp)
target_link_libraries(gman_normalizescale PRIVATE gman)
add_test(NAME normalizescale COMMAND gman_normalizescale)
set_tests_properties(normalizescale PROPERTIES
  LABELS unit)

add_executable(gman_normalized normalized_test.cpp)
target_link_libraries(gman_normalized PRIVATE gman)
add_test(NAME normalized COMMAND gman_normalized)
set_tests_properties(normalized PROPERTIES
  LABELS unit)

add_executable(gman_matrixgeneric matrixgeneric_test.cpp)
target_link_libraries(gman_matrixgeneric PRIVATE gman)
add_test(NAME matrixgeneric COMMAND gman_matrixgeneric)
set_tests_properties(matrixgeneric PROPERTIES
  LABELS unit)

add_executable(gman_matrixlu matrixlu_test.cpp)
target_link_libraries(gman_matrixlu PRIVATE gman gman_internal_headers)
add_test(NAME matrixlu COMMAND gman_matrixlu)
set_tests_properties(matrixlu PROPERTIES
  LABELS unit)

add_executable(gman_matrix4template matrix4template_test.cpp)
target_link_libraries(gman_matrix4template PRIVATE gman)
add_test(NAME matrix4template COMMAND gman_matrix4template)
set_tests_properties(matrix4template PROPERTIES
  LABELS unit)

add_executable(gman_noisedeterminism noisedeterminism_test.cpp)
target_link_libraries(gman_noisedeterminism PRIVATE gman gman_internal_headers)
add_test(NAME noisedeterminism COMMAND gman_noisedeterminism)
set_tests_properties(noisedeterminism PROPERTIES
  LABELS unit)

# Every noise, periodic and cellnoise form answers NaN for a non-finite
# coordinate or an unusable period, and the lattice's periodic value for a
# finite coordinate beyond RtInt's range. See tests/noisenonfinite_test.cpp.
add_executable(gman_noisenonfinite noisenonfinite_test.cpp)
target_link_libraries(gman_noisenonfinite PRIVATE gman gman_internal_headers)
add_test(NAME noisenonfinite COMMAND gman_noisenonfinite)
set_tests_properties(noisenonfinite PROPERTIES
  LABELS unit)

# A vertex the clipper introduces at a plane crossing carries the colour and
# alpha interpolated at the crossing, at hand-derived values.
add_executable(gman_clipcolor clipcolor_test.cpp)
target_link_libraries(gman_clipcolor PRIVATE gman gman_raster gman_internal_headers)
add_test(NAME clipcolor COMMAND gman_clipcolor)
set_tests_properties(clipcolor PROPERTIES
  LABELS unit)

# Two faces that share an edge clip it to the same vertices, over random quads
# under both projections with a finite and an unbounded far distance.
add_executable(gman_clipsharededge clipsharededge_test.cpp)
target_link_libraries(gman_clipsharededge PRIVATE gman gman_raster gman_internal_headers)
add_test(NAME clipsharededge COMMAND gman_clipsharededge)
set_tests_properties(clipsharededge PROPERTIES
  LABELS unit)

# A quad that faces the camera clips whole through the yon plane and orders by
# depth when the far distance is unbounded, over distances from 2^-6 to 2^59.
add_executable(gman_clipfarplane clipfarplane_test.cpp)
target_link_libraries(gman_clipfarplane PRIVATE gman gman_raster gman_internal_headers)
add_test(NAME clipfarplane COMMAND gman_clipfarplane)
set_tests_properties(clipfarplane PROPERTIES
  LABELS unit)

add_executable(gman_spacechain spacechain_test.cpp)
target_link_libraries(gman_spacechain PRIVATE gman gman_raster gman_internal_headers)
add_test(NAME spacechain COMMAND gman_spacechain)
set_tests_properties(spacechain PROPERTIES
  LABELS unit)

add_executable(gman_facescamera facescamera_test.cpp)
target_link_libraries(gman_facescamera PRIVATE gman gman_internal_headers)
add_test(NAME facescamera COMMAND gman_facescamera)
set_tests_properties(facescamera PROPERTIES
  LABELS unit)

add_executable(gman_viewingsystemfactory viewingsystemfactory_test.cpp)
target_link_libraries(gman_viewingsystemfactory PRIVATE gman gman_internal_headers)
add_test(NAME viewingsystemfactory COMMAND gman_viewingsystemfactory)
set_tests_properties(viewingsystemfactory PROPERTIES
  LABELS unit)

# Analytic primitive normals: finite-difference agreement,
# cross-primitive orientation consistency, inverse-transpose under a
# non-uniform scale.
add_executable(gman_normals normals_test.cpp)
target_link_libraries(gman_normals PRIVATE gman gman_raster)
add_test(NAME normals COMMAND gman_normals)
# The inverse-transpose proof (item 3) tessellates a real sphere through
# GMANRasterPrimitiveFactory, which falls back to dlopen'ing "libmatte.so"
# when no RiSurface is set -- the same bare-name lookup gman itself relies
# on the build tree being on the runtime search path for.
set_tests_properties(normals PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# Scale- and placement-invariance of
# GMANRasterPrimitiveFactory::getRSPolygonMesh's ear-clipping
# classification: nine hand-built rings at six scales in two placements, a
# randomized star-shaped stress, and degenerate input.
add_executable(gman_triangulation triangulation_test.cpp)
target_link_libraries(gman_triangulation PRIVATE gman gman_raster gman_internal_headers)
add_test(NAME triangulation COMMAND gman_triangulation)
# getRSPolygonMesh falls back to dlopen'ing "libmatte.so" when no RiSurface
# is set, the same bare-name lookup gman itself relies on the build tree
# being on the runtime search path for.
set_tests_properties(triangulation PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# GeneralPolygon hole bridging: getRSPolygonMesh merges each hole into the
# outer loop by Eberly's method before handing the ring to the same
# triangulateEarClipping loop 1 already uses. See tests/generalpolygon_test.cpp.
add_executable(gman_generalpolygon generalpolygon_test.cpp)
target_link_libraries(gman_generalpolygon PRIVATE gman gman_raster gman_internal_headers)
add_test(NAME generalpolygon COMMAND gman_generalpolygon)
# getRSPolygonMesh falls back to dlopen'ing "libmatte.so" when no
# RiSurface is set, the same bare-name lookup gman itself relies on the
# build tree being on the runtime search path for.
set_tests_properties(generalpolygon PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# The actual gate: a real end-to-end render, read back and measured
# against the hand-derived silhouette geometry.
add_executable(gman_silhouette silhouette_test.cpp)
target_link_libraries(gman_silhouette PRIVATE gman TIFF::TIFF)

set(GMAN_SILHOUETTE_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/silhouette-run")
file(MAKE_DIRECTORY "${GMAN_SILHOUETTE_WORKDIR}")

add_test(NAME silhouette
  COMMAND gman_silhouette $<TARGET_FILE:gman_cli>
  WORKING_DIRECTORY "${GMAN_SILHOUETTE_WORKDIR}")
set_tests_properties(silhouette PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# An in-world Rotate must compose ahead of the transforms declared after it,
# about the world origin, not the camera (GMANGraphicState::buildTransform).
add_executable(gman_rotate rotate_test.cpp)
target_link_libraries(gman_rotate PRIVATE gman TIFF::TIFF)

set(GMAN_ROTATE_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/rotate-run")
file(MAKE_DIRECTORY "${GMAN_ROTATE_WORKDIR}")

add_test(NAME rotate
  COMMAND gman_rotate $<TARGET_FILE:gman_cli>
                      "${CMAKE_CURRENT_SOURCE_DIR}/rib/rotate.rib"
  WORKING_DIRECTORY "${GMAN_ROTATE_WORKDIR}")
set_tests_properties(rotate PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# Proof item 6 (secondary, visual): the same sphere at several RiTranslate
# offsets.
add_executable(gman_transforms transforms_test.cpp)
target_link_libraries(gman_transforms PRIVATE gman TIFF::TIFF)

set(GMAN_TRANSFORMS_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/transforms-run")
file(MAKE_DIRECTORY "${GMAN_TRANSFORMS_WORKDIR}")

add_test(NAME transforms
  COMMAND gman_transforms $<TARGET_FILE:gman_cli>
                          "${CMAKE_CURRENT_SOURCE_DIR}/rib/transforms.rib"
  WORKING_DIRECTORY "${GMAN_TRANSFORMS_WORKDIR}")
set_tests_properties(transforms PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# Proof items 4-6: the N.L=0 terminator, RiSides 1 vs RiSides 2, and the
# golden image (tests/rib/lights.rib against tests/rib/lights_golden.tif).
add_executable(gman_lighting lighting_test.cpp)
target_link_libraries(gman_lighting PRIVATE gman TIFF::TIFF)

set(GMAN_LIGHTING_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/lighting-run")
file(MAKE_DIRECTORY "${GMAN_LIGHTING_WORKDIR}")

add_test(NAME lighting
  COMMAND gman_lighting $<TARGET_FILE:gman_cli>
                        "${CMAKE_CURRENT_SOURCE_DIR}/rib"
  WORKING_DIRECTORY "${GMAN_LIGHTING_WORKDIR}")
set_tests_properties(lighting PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# GMAN_LIGHT_SPOT: tests/rib/spotlight.rib puts the light on a disk's own
# axis, so a point inside coneangle is lit, a point past it is not, and
# the boundary between them tapers over conedeltaangle rather than
# stepping. tests/rib/spotlight_beam.rib is the same scene at a lower
# intensity, isolating beamdistribution's own falloff from that taper and
# from exposure saturation; gman_spotlight renders and checks both.
add_executable(gman_spotlight spotlight_test.cpp)
target_link_libraries(gman_spotlight PRIVATE gman TIFF::TIFF)

set(GMAN_SPOTLIGHT_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/spotlight-run")
file(MAKE_DIRECTORY "${GMAN_SPOTLIGHT_WORKDIR}")

add_test(NAME spotlight
  COMMAND gman_spotlight $<TARGET_FILE:gman_cli>
                         "${CMAKE_CURRENT_SOURCE_DIR}/rib"
  WORKING_DIRECTORY "${GMAN_SPOTLIGHT_WORKDIR}")
set_tests_properties(spotlight PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# Step 3/5: all seven quadric primitives in one scene, golden-image
# regression via the shared harness (tests/goldenimage.h).
add_executable(gman_quadrics quadrics_test.cpp)
target_link_libraries(gman_quadrics PRIVATE gman TIFF::TIFF)

set(GMAN_QUADRICS_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/quadrics-run")
file(MAKE_DIRECTORY "${GMAN_QUADRICS_WORKDIR}")

add_test(NAME quadrics
  COMMAND gman_quadrics $<TARGET_FILE:gman_cli>
                        "${CMAKE_CURRENT_SOURCE_DIR}/rib"
  WORKING_DIRECTORY "${GMAN_QUADRICS_WORKDIR}")
set_tests_properties(quadrics PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# GMANParaboloid's points and normals follow RenderMan's radius,
# rmax * sqrt(z / zmax), written out from the specification.
add_executable(gman_paraboloid paraboloid_test.cpp)
target_link_libraries(gman_paraboloid PRIVATE gman)

add_test(NAME paraboloid COMMAND gman_paraboloid)
set_tests_properties(paraboloid PROPERTIES
  LABELS unit)

# `Paraboloid 1 0.5 2 360` broadside under an orthographic camera: every
# renderer's silhouette matches RenderMan's radius. See
# tests/paraboloidrender_test.cpp.
add_executable(gman_paraboloidrender paraboloidrender_test.cpp)
target_link_libraries(gman_paraboloidrender PRIVATE gman TIFF::TIFF)
add_dependencies(gman_paraboloidrender gman_zbuffer gman_matte)

set(GMAN_PARABOLOIDRENDER_ZBUFFER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/paraboloidrender-zbuffer-run")
file(MAKE_DIRECTORY "${GMAN_PARABOLOIDRENDER_ZBUFFER_WORKDIR}")

add_test(NAME paraboloidrender_zbuffer
  COMMAND gman_paraboloidrender $<TARGET_FILE:gman_cli>
                                "${CMAKE_CURRENT_SOURCE_DIR}/rib" gmanzbuffer
  WORKING_DIRECTORY "${GMAN_PARABOLOIDRENDER_ZBUFFER_WORKDIR}")
set_tests_properties(paraboloidrender_zbuffer PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

if(GMAN_BUILD_RAYTRACER)
  add_dependencies(gman_paraboloidrender gman_raytracer)

  set(GMAN_PARABOLOIDRENDER_RAYTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/paraboloidrender-raytracer-run")
  file(MAKE_DIRECTORY "${GMAN_PARABOLOIDRENDER_RAYTRACER_WORKDIR}")

  add_test(NAME paraboloidrender_raytracer
    COMMAND gman_paraboloidrender $<TARGET_FILE:gman_cli>
                                  "${CMAKE_CURRENT_SOURCE_DIR}/rib" gmanraytracer
    WORKING_DIRECTORY "${GMAN_PARABOLOIDRENDER_RAYTRACER_WORKDIR}")
  set_tests_properties(paraboloidrender_raytracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

if(GMAN_BUILD_PATHTRACER)
  add_dependencies(gman_paraboloidrender gman_pathtracer)

  set(GMAN_PARABOLOIDRENDER_PATHTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/paraboloidrender-pathtracer-run")
  file(MAKE_DIRECTORY "${GMAN_PARABOLOIDRENDER_PATHTRACER_WORKDIR}")

  add_test(NAME paraboloidrender_pathtracer
    COMMAND gman_paraboloidrender $<TARGET_FILE:gman_cli>
                                  "${CMAKE_CURRENT_SOURCE_DIR}/rib" gmanpathtracer
    WORKING_DIRECTORY "${GMAN_PARABOLOIDRENDER_PATHTRACER_WORKDIR}")
  set_tests_properties(paraboloidrender_pathtracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

if(GMAN_BUILD_RAYTRACER AND GMAN_BUILD_RADIOSITY)
  add_dependencies(gman_paraboloidrender gman_radiosity)

  set(GMAN_PARABOLOIDRENDER_RADIOSITY_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/paraboloidrender-radiosity-run")
  file(MAKE_DIRECTORY "${GMAN_PARABOLOIDRENDER_RADIOSITY_WORKDIR}")

  add_test(NAME paraboloidrender_radiosity
    COMMAND gman_paraboloidrender $<TARGET_FILE:gman_cli>
                                  "${CMAKE_CURRENT_SOURCE_DIR}/rib" gmanraytracer radiosity
    WORKING_DIRECTORY "${GMAN_PARABOLOIDRENDER_RADIOSITY_WORKDIR}")
  set_tests_properties(paraboloidrender_radiosity PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# Step 3/5: RiScreenWindow + RiCropWindow together under perspective, plus
# an unrecognized RiFrameAspectRatio proving the skip path does not desync.
add_executable(gman_screenwindow screenwindow_test.cpp)
target_link_libraries(gman_screenwindow PRIVATE gman TIFF::TIFF)

set(GMAN_SCREENWINDOW_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/screenwindow-run")
file(MAKE_DIRECTORY "${GMAN_SCREENWINDOW_WORKDIR}")

add_test(NAME screenwindow
  COMMAND gman_screenwindow $<TARGET_FILE:gman_cli>
                            "${CMAKE_CURRENT_SOURCE_DIR}/rib"
  WORKING_DIRECTORY "${GMAN_SCREENWINDOW_WORKDIR}")
set_tests_properties(screenwindow PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# Step 3/5: a cylinder straddling both the near and the far clip plane.
add_executable(gman_clipping clipping_test.cpp)
target_link_libraries(gman_clipping PRIVATE gman TIFF::TIFF)

set(GMAN_CLIPPING_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/clipping-run")
file(MAKE_DIRECTORY "${GMAN_CLIPPING_WORKDIR}")

add_test(NAME clipping
  COMMAND gman_clipping $<TARGET_FILE:gman_cli>
                        "${CMAKE_CURRENT_SOURCE_DIR}/rib"
  WORKING_DIRECTORY "${GMAN_CLIPPING_WORKDIR}")
set_tests_properties(clipping PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# Step 3/5: matte, plastic and metal side by side under identical lighting.
add_executable(gman_shaders shaders_test.cpp)
target_link_libraries(gman_shaders PRIVATE gman TIFF::TIFF)

set(GMAN_SHADERS_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/shaders-run")
file(MAKE_DIRECTORY "${GMAN_SHADERS_WORKDIR}")

add_test(NAME shaders
  COMMAND gman_shaders $<TARGET_FILE:gman_cli>
                       "${CMAKE_CURRENT_SOURCE_DIR}/rib"
  WORKING_DIRECTORY "${GMAN_SHADERS_WORKDIR}")
set_tests_properties(shaders PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# RIB's Quantize keyword, end to end: parsed, honoured by
# GMANOutput::save and reflected in the bytes TIFF and PNM write, a request
# a driver cannot store stopping the file with an error, and a zero "one"
# writing unclamped 32-bit float to TIFF and stopping the file for PNM.
add_executable(gman_quantize quantize_test.cpp)
target_link_libraries(gman_quantize PRIVATE gman TIFF::TIFF)

set(GMAN_QUANTIZE_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/quantize-run")
file(MAKE_DIRECTORY "${GMAN_QUANTIZE_WORKDIR}")

add_test(NAME quantize
  COMMAND gman_quantize $<TARGET_FILE:gman_cli>
                        "${CMAKE_CURRENT_SOURCE_DIR}/rib"
  WORKING_DIRECTORY "${GMAN_QUANTIZE_WORKDIR}")
set_tests_properties(quantize PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# The sample depth of file output, chosen by gman --bit-depth or by Quantize
# "rgba", end to end: 16-bit PNM, PNG and TIFF, an explicit Quantize that
# contradicts the flag stopping the file, a JPEG refusing 16 bits and
# OpenEXR ignoring the flag. The PNG reads compile only under GMAN_WITH_PNG.
add_executable(gman_bitdepth bitdepth_test.cpp)
target_link_libraries(gman_bitdepth PRIVATE TIFF::TIFF)
if(GMAN_WITH_PNG)
  target_compile_definitions(gman_bitdepth PRIVATE GMAN_WITH_PNG)
  target_link_libraries(gman_bitdepth PRIVATE PNG::PNG)
endif()

set(GMAN_BITDEPTH_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/bitdepth-run")
file(MAKE_DIRECTORY "${GMAN_BITDEPTH_WORKDIR}")

add_test(NAME bitdepth
  COMMAND gman_bitdepth $<TARGET_FILE:gman_cli>
                        "${CMAKE_CURRENT_SOURCE_DIR}/rib"
  WORKING_DIRECTORY "${GMAN_BITDEPTH_WORKDIR}")
set_tests_properties(bitdepth PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

add_executable(gman_colorquantizeset colorquantizeset_test.cpp)
target_link_libraries(gman_colorquantizeset PRIVATE gman)

add_test(NAME colorquantizeset COMMAND gman_colorquantizeset)
set_tests_properties(colorquantizeset PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# Step 4: RIB tokenizer robustness on malformed input -- an unterminated
# string, an unbalanced bracket, a file truncated mid-keyword -- each
# under its own hard timeout (see tests/ribmalformed_test.cpp).
add_executable(gman_ribmalformed ribmalformed_test.cpp)
target_link_libraries(gman_ribmalformed PRIVATE gman)

add_test(NAME ribmalformed
  COMMAND gman_ribmalformed $<TARGET_FILE:gman_cli>
                            "${CMAKE_CURRENT_SOURCE_DIR}/rib/malformed")
set_tests_properties(ribmalformed PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# Guards against a RIB-supplied parameter array shorter than its declared
# class reading past its own allocation instead of stopping the file with
# RIE_CONSISTENCY. See tests/paramclamp_test.cpp.
add_executable(gman_paramclamp paramclamp_test.cpp)
target_link_libraries(gman_paramclamp PRIVATE gman TIFF::TIFF)

set(GMAN_PARAMCLAMP_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/paramclamp-run")
file(MAKE_DIRECTORY "${GMAN_PARAMCLAMP_WORKDIR}")

add_test(NAME paramclamp
  COMMAND gman_paramclamp $<TARGET_FILE:gman_cli>
                          "${CMAKE_CURRENT_SOURCE_DIR}/rib/malformed"
  WORKING_DIRECTORY "${GMAN_PARAMCLAMP_WORKDIR}")
set_tests_properties(paramclamp PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# A RIB integer literal beyond RtInt's range raises RIE_RANGE in the
# tokenizer; nextInt and toRtIntVector use the value as is. See
# tests/ribintegerbounds_test.cpp.
add_executable(gman_ribintegerbounds ribintegerbounds_test.cpp)
target_link_libraries(gman_ribintegerbounds PRIVATE gman)

add_test(NAME ribintegerbounds
  COMMAND gman_ribintegerbounds $<TARGET_FILE:gman_cli>
                                 "${CMAKE_CURRENT_SOURCE_DIR}/rib/malformed")
set_tests_properties(ribintegerbounds PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# A RIB request whose declared counts no RtInt holds, or whose arrays fall
# short of them, stops the file instead of allocating for it. Each run writes
# malformed_out.tif into its working directory. See
# tests/ribcountbounds_test.cpp.
add_executable(gman_ribcountbounds ribcountbounds_test.cpp)
target_link_libraries(gman_ribcountbounds PRIVATE gman TIFF::TIFF)

set(GMAN_RIBCOUNTBOUNDS_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/ribcountbounds-run")
file(MAKE_DIRECTORY "${GMAN_RIBCOUNTBOUNDS_WORKDIR}")

add_test(NAME ribcountbounds
  COMMAND gman_ribcountbounds $<TARGET_FILE:gman_cli>
                              "${CMAKE_CURRENT_SOURCE_DIR}/rib/malformed"
  WORKING_DIRECTORY "${GMAN_RIBCOUNTBOUNDS_WORKDIR}")
set_tests_properties(ribcountbounds PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# Polygon and the seven quadrics built their GMANParameterList with no
# suppliedCounts at all, so a short array read past its own allocation
# instead of stopping the file with RIE_CONSISTENCY. See
# tests/geometryparamclamp_test.cpp.
add_executable(gman_geometryparamclamp geometryparamclamp_test.cpp)
target_link_libraries(gman_geometryparamclamp PRIVATE gman TIFF::TIFF)

set(GMAN_GEOMETRYPARAMCLAMP_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/geometryparamclamp-run")
file(MAKE_DIRECTORY "${GMAN_GEOMETRYPARAMCLAMP_WORKDIR}")

add_test(NAME geometryparamclamp
  COMMAND gman_geometryparamclamp $<TARGET_FILE:gman_cli>
                                  "${CMAKE_CURRENT_SOURCE_DIR}/rib/malformed"
  WORKING_DIRECTORY "${GMAN_GEOMETRYPARAMCLAMP_WORKDIR}")
set_tests_properties(geometryparamclamp PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# A RIB-supplied parameter array longer than its declared class warns and
# truncates. See tests/paramoversupply_test.cpp.
add_executable(gman_paramoversupply paramoversupply_test.cpp)
target_link_libraries(gman_paramoversupply PRIVATE gman TIFF::TIFF)

set(GMAN_PARAMOVERSUPPLY_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/paramoversupply-run")
file(MAKE_DIRECTORY "${GMAN_PARAMOVERSUPPLY_WORKDIR}")

add_test(NAME paramoversupply
  COMMAND gman_paramoversupply $<TARGET_FILE:gman_cli>
                               "${CMAKE_CURRENT_SOURCE_DIR}/rib/malformed"
  WORKING_DIRECTORY "${GMAN_PARAMOVERSUPPLY_WORKDIR}")
set_tests_properties(paramoversupply PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# Guards against a declared-integer parameter being stored as RtFloat and
# read back through an (int*) cast -- float bits reinterpreted as an
# integer, not precision loss. See tests/paramlistdeclaredtype_test.cpp;
# its own final check drives GMANRIBParse in process (RiBegin dlopens the
# default renderer by bare name, hence the same
# LD_LIBRARY_PATH/DYLD_LIBRARY_PATH as tests/basicstate.c).
add_executable(gman_paramlistdeclaredtype paramlistdeclaredtype_test.cpp)
target_link_libraries(gman_paramlistdeclaredtype PRIVATE gman gman_internal_headers)

add_test(NAME paramlistdeclaredtype
  COMMAND gman_paramlistdeclaredtype $<TARGET_FILE:gman_cli>
                                      "${CMAKE_CURRENT_SOURCE_DIR}/rib/malformed")
set_tests_properties(paramlistdeclaredtype PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# A RIB parameter whose literal kind contradicts its declared type stops the
# file with RIE_CONSISTENCY. See tests/paramliteraltype_test.cpp and
# tests/paramrejection.h; its own final check drives GMANRIBParse in process,
# hence gman_internal_headers and the same LD_LIBRARY_PATH/DYLD_LIBRARY_PATH as
# tests/basicstate.c.
add_executable(gman_paramliteraltype paramliteraltype_test.cpp)
target_link_libraries(gman_paramliteraltype PRIVATE gman gman_internal_headers TIFF::TIFF)

set(GMAN_PARAMLITERALTYPE_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/paramliteraltype-run")
file(MAKE_DIRECTORY "${GMAN_PARAMLITERALTYPE_WORKDIR}")

add_test(NAME paramliteraltype
  COMMAND gman_paramliteraltype $<TARGET_FILE:gman_cli>
                      "${CMAKE_CURRENT_SOURCE_DIR}/rib/malformed"
  WORKING_DIRECTORY "${GMAN_PARAMLITERALTYPE_WORKDIR}")
set_tests_properties(paramliteraltype PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# RIB's PixelVariance reaches GMANOptions, which reads 0 when none is set. See
# tests/ribpixelvariance_test.cpp.
add_executable(gman_ribpixelvariance ribpixelvariance_test.cpp)
target_link_libraries(gman_ribpixelvariance PRIVATE gman gman_internal_headers)

add_test(NAME ribpixelvariance
  COMMAND gman_ribpixelvariance "${CMAKE_CURRENT_SOURCE_DIR}/rib")
set_tests_properties(ribpixelvariance PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# A RIB parameter supplied with fewer values than one element of its declared
# type stops the file with RIE_CONSISTENCY. See tests/paramshortcount_test.cpp.
add_executable(gman_paramshortcount paramshortcount_test.cpp)
target_link_libraries(gman_paramshortcount PRIVATE gman TIFF::TIFF)

set(GMAN_PARAMSHORTCOUNT_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/paramshortcount-run")
file(MAKE_DIRECTORY "${GMAN_PARAMSHORTCOUNT_WORKDIR}")

add_test(NAME paramshortcount
  COMMAND gman_paramshortcount $<TARGET_FILE:gman_cli>
                      "${CMAKE_CURRENT_SOURCE_DIR}/rib/malformed"
  WORKING_DIRECTORY "${GMAN_PARAMSHORTCOUNT_WORKDIR}")
set_tests_properties(paramshortcount PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# A RIB parameter declaring more values than an int can count stops the file
# with RIE_CONSISTENCY. See tests/paramhugecount_test.cpp.
add_executable(gman_paramhugecount paramhugecount_test.cpp)
target_link_libraries(gman_paramhugecount PRIVATE gman TIFF::TIFF)

set(GMAN_PARAMHUGECOUNT_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/paramhugecount-run")
file(MAKE_DIRECTORY "${GMAN_PARAMHUGECOUNT_WORKDIR}")

add_test(NAME paramhugecount
  COMMAND gman_paramhugecount $<TARGET_FILE:gman_cli>
                      "${CMAKE_CURRENT_SOURCE_DIR}/rib/malformed"
  WORKING_DIRECTORY "${GMAN_PARAMHUGECOUNT_WORKDIR}")
set_tests_properties(paramhugecount PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# GMANRIBTokenize::parseString gained escape decoding so an embedded \"
# stops desyncing the parse. See tests/ribstringescape_test.cpp; its own
# in-process check drives GMANRIBParse directly, hence the same
# LD_LIBRARY_PATH/DYLD_LIBRARY_PATH as tests/basicstate.c.
add_executable(gman_ribstringescape ribstringescape_test.cpp)
target_link_libraries(gman_ribstringescape PRIVATE gman gman_internal_headers)

add_test(NAME ribstringescape
  COMMAND gman_ribstringescape $<TARGET_FILE:gman_cli>
                               "${CMAKE_CURRENT_SOURCE_DIR}/rib")
set_tests_properties(ribstringescape PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# GMANRIBParse::parsePoints derives npoints from "P"'s float count. See
# tests/pointscount_test.cpp; its in-process check drives GMANRIBParse
# directly against a CapturingRenderMan overriding RiPointsV, the same
# technique tests/paramlistdeclaredtype_test.cpp's check 5 and
# tests/ribstringescape_test.cpp use, hence the same
# LD_LIBRARY_PATH/DYLD_LIBRARY_PATH as tests/basicstate.c.
add_executable(gman_pointscount pointscount_test.cpp)
target_link_libraries(gman_pointscount PRIVATE gman gman_internal_headers)

add_test(NAME pointscount
  COMMAND gman_pointscount "${CMAKE_CURRENT_SOURCE_DIR}/rib")
set_tests_properties(pointscount PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# GMANRIBParse falls back to the RI-mandated overload of 14 requests when
# renderMan is not a GMANRenderManImpl. See tests/ribparsefallback_test.cpp;
# its in-process check hands the parser a GMANASCII, so gmanascii.cpp is
# compiled directly into this executable rather than dlopened, needing the
# same LD_LIBRARY_PATH/DYLD_LIBRARY_PATH as tests/basicstate.c.
add_executable(gman_ribparsefallback ribparsefallback_test.cpp
  "${CMAKE_SOURCE_DIR}/libgmanrib/gmanascii.cpp")
target_include_directories(gman_ribparsefallback PRIVATE "${CMAKE_SOURCE_DIR}/libgmanrib")
target_link_libraries(gman_ribparsefallback PRIVATE gman gman_internal_headers)

add_test(NAME ribparsefallback
  COMMAND gman_ribparsefallback "${CMAKE_CURRENT_SOURCE_DIR}/rib")
set_tests_properties(ribparsefallback PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# ColorSamples sets the number of floats Color and Opacity carry; GMAN shades
# in three-component RGB only. See tests/colorsamples_test.cpp.
add_executable(gman_colorsamples colorsamples_test.cpp
  "${CMAKE_SOURCE_DIR}/libgmanrib/gmanascii.cpp")
target_include_directories(gman_colorsamples PRIVATE "${CMAKE_SOURCE_DIR}/libgmanrib")
target_link_libraries(gman_colorsamples PRIVATE gman gman_internal_headers)

add_test(NAME colorsamples
  COMMAND gman_colorsamples "${CMAKE_CURRENT_SOURCE_DIR}/rib")
set_tests_properties(colorsamples PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# GMANASCII writes Color and Opacity at the ColorSamples count. See tests/ribwritercolorcount_test.cpp.
add_executable(gman_ribwritercolorcount ribwritercolorcount_test.cpp
  "${CMAKE_SOURCE_DIR}/libgmanrib/gmanascii.cpp")
target_include_directories(gman_ribwritercolorcount PRIVATE "${CMAKE_SOURCE_DIR}/libgmanrib")
target_link_libraries(gman_ribwritercolorcount PRIVATE gman gman_internal_headers)

add_test(NAME ribwritercolorcount COMMAND gman_ribwritercolorcount)
set_tests_properties(ribwritercolorcount PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# A Transform, ConcatTransform or inline Basis matrix of other than 16 values
# is RIE_CONSISTENCY; a non-number in one is RIE_SYNTAX. See
# tests/ribmatrixlength_test.cpp.
add_executable(gman_ribmatrixlength ribmatrixlength_test.cpp
  "${CMAKE_SOURCE_DIR}/libgmanrib/gmanascii.cpp")
target_include_directories(gman_ribmatrixlength PRIVATE "${CMAKE_SOURCE_DIR}/libgmanrib")
target_link_libraries(gman_ribmatrixlength PRIVATE gman gman_internal_headers)

add_test(NAME ribmatrixlength
  COMMAND gman_ribmatrixlength "${CMAKE_CURRENT_SOURCE_DIR}/rib")
set_tests_properties(ribmatrixlength PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# A number after a complete RIB request is RIE_SYNTAX through RiErrorHandler,
# and the next request still parses. See tests/ribstraynumber_test.cpp.
add_executable(gman_ribstraynumber ribstraynumber_test.cpp
  "${CMAKE_SOURCE_DIR}/libgmanrib/gmanascii.cpp")
target_include_directories(gman_ribstraynumber PRIVATE "${CMAKE_SOURCE_DIR}/libgmanrib")
target_link_libraries(gman_ribstraynumber PRIVATE gman gman_internal_headers)

add_test(NAME ribstraynumber
  COMMAND gman_ribstraynumber "${CMAKE_CURRENT_SOURCE_DIR}/rib")
set_tests_properties(ribstraynumber PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# A string after a complete RIB request is RIE_SYNTAX through RiErrorHandler,
# and the next request still parses. See tests/ribstraystring_test.cpp.
add_executable(gman_ribstraystring ribstraystring_test.cpp
  "${CMAKE_SOURCE_DIR}/libgmanrib/gmanascii.cpp")
target_include_directories(gman_ribstraystring PRIVATE "${CMAKE_SOURCE_DIR}/libgmanrib")
target_link_libraries(gman_ribstraystring PRIVATE gman gman_internal_headers)

add_test(NAME ribstraystring
  COMMAND gman_ribstraystring "${CMAKE_CURRENT_SOURCE_DIR}/rib")
set_tests_properties(ribstraystring PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# GMANRIBTokenize::consumeWhitespace, isKeyToken and isNumToken classify a
# stream byte. See tests/ribctypeunsigned_test.cpp; it drives getNext
# directly on an istringstream, so it dlopens nothing.
add_executable(gman_ribctypeunsigned ribctypeunsigned_test.cpp)
target_link_libraries(gman_ribctypeunsigned PRIVATE gman gman_internal_headers)

add_test(NAME ribctypeunsigned COMMAND gman_ribctypeunsigned)
set_tests_properties(ribctypeunsigned PROPERTIES LABELS unit)

# GMANRIBTokenize::getNext parses an integer literal straight into RtInt. See
# tests/ribintegerparse_test.cpp.
add_executable(gman_ribintegerparse ribintegerparse_test.cpp)
target_link_libraries(gman_ribintegerparse PRIVATE gman gman_internal_headers)

add_test(NAME ribintegerparse COMMAND gman_ribintegerparse)
set_tests_properties(ribintegerparse PROPERTIES LABELS unit)

# gman::asciiLower, gman::equalsIgnoreCase and gman::LessIgnoreCase fold only
# the ASCII letters, whatever the locale: every byte, the C locale, each locale
# the host has, the bytes beside each letter range and constant evaluation. See
# tests/asciicase_test.cpp.
add_executable(gman_asciicase asciicase_test.cpp)
target_link_libraries(gman_asciicase PRIVATE gman_internal_headers)

add_test(NAME asciicase COMMAND gman_asciicase)
set_tests_properties(asciicase PROPERTIES LABELS unit)

# GMANRIBParse::findRequest matches a request name without regard to ASCII
# case, and GMANRIBTokenize::getNext keeps the author's spelling. See
# tests/ribrequestcase_test.cpp.
add_executable(gman_ribrequestcase ribrequestcase_test.cpp)
target_link_libraries(gman_ribrequestcase PRIVATE gman gman_internal_headers)

add_test(NAME ribrequestcase COMMAND gman_ribrequestcase)
set_tests_properties(ribrequestcase PROPERTIES LABELS unit)

# A basis name and a pixel filter name match without regard to ASCII case in
# Basis, PixelFilter, MakeTexture and MakeLatLongEnvironment. See
# tests/ribnamecase_test.cpp.
add_executable(gman_ribnamecase ribnamecase_test.cpp
  "${CMAKE_SOURCE_DIR}/libgmanrib/gmanascii.cpp")
target_include_directories(gman_ribnamecase PRIVATE "${CMAKE_SOURCE_DIR}/libgmanrib")
target_link_libraries(gman_ribnamecase PRIVATE gman gman_internal_headers)

add_test(NAME ribnamecase
  COMMAND gman_ribnamecase "${CMAKE_CURRENT_SOURCE_DIR}/rib")
set_tests_properties(ribnamecase PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# Compares gman::pluginFileName with the file name of each plugin target. See
# tests/pluginfilename_test.cpp.
add_executable(gman_pluginfilename pluginfilename_test.cpp)
target_link_libraries(gman_pluginfilename PRIVATE gman)

add_test(NAME pluginfilename
  COMMAND gman_pluginfilename
          gmanzbuffer $<TARGET_FILE_NAME:gman_zbuffer>
          matte $<TARGET_FILE_NAME:gman_matte>
          gmanrib $<TARGET_FILE_NAME:gman_rib>)
set_tests_properties(pluginfilename PROPERTIES LABELS unit)

# Bilinear and bicubic Patch rasterization. See tests/patchnorender_test.cpp.
add_executable(gman_patchnorender patchnorender_test.cpp)
target_link_libraries(gman_patchnorender PRIVATE gman TIFF::TIFF)

set(GMAN_PATCHNORENDER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/patchnorender-run")
file(MAKE_DIRECTORY "${GMAN_PATCHNORENDER_WORKDIR}")

add_test(NAME patchnorender
  COMMAND gman_patchnorender $<TARGET_FILE:gman_cli>
                             "${CMAKE_CURRENT_SOURCE_DIR}/rib"
  WORKING_DIRECTORY "${GMAN_PATCHNORENDER_WORKDIR}")
set_tests_properties(patchnorender PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# Bilinear and bicubic PatchMesh rasterization. See tests/patchmesh_test.cpp:
# hand-computed control-grid points (bilinear and bicubic, periodic and
# nonperiodic, mixed wrap) checked against GMANPatchMesh directly, plus
# every tests/rib/patchmesh_*.rib fixture rendered and read back.
add_executable(gman_patchmesh patchmesh_test.cpp)
target_link_libraries(gman_patchmesh PRIVATE gman gman_raster TIFF::TIFF)

set(GMAN_PATCHMESH_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/patchmesh-run")
file(MAKE_DIRECTORY "${GMAN_PATCHMESH_WORKDIR}")

add_test(NAME patchmesh
  COMMAND gman_patchmesh $<TARGET_FILE:gman_cli>
                         "${CMAKE_CURRENT_SOURCE_DIR}/rib"
  WORKING_DIRECTORY "${GMAN_PATCHMESH_WORKDIR}")
set_tests_properties(patchmesh PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# No other test renders a genuinely asymmetric partial sphere's image
# (transforms.rib's Sphere 0.5 -0.5 0.5 360 is a full sphere). This is
# the end-to-end proof of GMANSphere::getLocation's zmin/zmax handling.
add_executable(gman_partialsphere partialsphere_test.cpp)
target_link_libraries(gman_partialsphere PRIVATE gman TIFF::TIFF)

set(GMAN_PARTIALSPHERE_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/partialsphere-run")
file(MAKE_DIRECTORY "${GMAN_PARTIALSPHERE_WORKDIR}")

add_test(NAME partialsphere
  COMMAND gman_partialsphere $<TARGET_FILE:gman_cli>
                              "${CMAKE_CURRENT_SOURCE_DIR}/rib"
  WORKING_DIRECTORY "${GMAN_PARTIALSPHERE_WORKDIR}")
set_tests_properties(partialsphere PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# RISpec pixel-reconstruction filters (box, triangle, gaussian,
# catmull-rom, sinc): a pure unit test on gmanfilters.cpp, no gman binary.
# See tests/filters_test.cpp for which of the five were wrong and why.
add_executable(gman_filters filters_test.cpp)
target_link_libraries(gman_filters PRIVATE gman)
add_test(NAME filters COMMAND gman_filters)
set_tests_properties(filters PROPERTIES
  LABELS unit)

# gman::OutputTIFF::save writes the samples its DisplayMode names. Direct test
# against gman::OutputTIFF, no gman binary, in the test's own working
# directory: "rgb" writes 3 samples and no tag, "rgba" keeps 4 and tags the
# fourth EXTRASAMPLE_ASSOCALPHA, "a" writes the coverage as 1 MinIsBlack
# sample with no tag at 8 bits, 16 bits and as float, and "z" stops with
# RIE_UNIMPLEMENT and no file.
add_executable(gman_tiffdisplaymode tiffdisplaymode_test.cpp)
target_link_libraries(gman_tiffdisplaymode PRIVATE gman TIFF::TIFF gman_internal_headers)

set(GMAN_TIFFDISPLAYMODE_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/tiffdisplaymode-run")
file(MAKE_DIRECTORY "${GMAN_TIFFDISPLAYMODE_WORKDIR}")

add_test(NAME tiffdisplaymode
  COMMAND gman_tiffdisplaymode
  WORKING_DIRECTORY "${GMAN_TIFFDISPLAYMODE_WORKDIR}")
set_tests_properties(tiffdisplaymode PROPERTIES
  LABELS integration)

# The text a written image carries: gman::OutputTIFF stores the Software tag
# "gman X.Y.Z" and no ImageDescription, and gman::OutputPNG stores one tEXt
# chunk, keyword Software, with the same text. Direct test against those
# classes, no gman binary, in the test's working directory. The PNG check
# compiles and links only under GMAN_WITH_PNG.
add_executable(gman_imagemetadata imagemetadata_test.cpp)
target_link_libraries(gman_imagemetadata PRIVATE gman TIFF::TIFF gman_internal_headers)
if(GMAN_WITH_PNG)
  target_compile_definitions(gman_imagemetadata PRIVATE GMAN_WITH_PNG)
  target_link_libraries(gman_imagemetadata PRIVATE PNG::PNG)
endif()

set(GMAN_IMAGEMETADATA_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/imagemetadata-run")
file(MAKE_DIRECTORY "${GMAN_IMAGEMETADATA_WORKDIR}")

add_test(NAME imagemetadata
  COMMAND gman_imagemetadata "${PROJECT_VERSION}"
  WORKING_DIRECTORY "${GMAN_IMAGEMETADATA_WORKDIR}")
set_tests_properties(imagemetadata PROPERTIES
  LABELS integration)

# A Projection with no explicit "fov" defaults to 90 per RISpec 3.2,
# rather than throwing.
add_executable(gman_fovdefault fovdefault_test.cpp)
target_link_libraries(gman_fovdefault PRIVATE gman TIFF::TIFF)

set(GMAN_FOVDEFAULT_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/fovdefault-run")
file(MAKE_DIRECTORY "${GMAN_FOVDEFAULT_WORKDIR}")

add_test(NAME fovdefault
  COMMAND gman_fovdefault $<TARGET_FILE:gman_cli>
  WORKING_DIRECTORY "${GMAN_FOVDEFAULT_WORKDIR}")
set_tests_properties(fovdefault PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# Guards against Surface before AttributeBegin/FrameBegin double-freeing
# a dlopen'd shader module on the attributesStack copy both requests make.
add_executable(gman_attributescopy attributescopy_test.cpp)
target_link_libraries(gman_attributescopy PRIVATE gman TIFF::TIFF)

set(GMAN_ATTRIBUTESCOPY_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/attributescopy-run")
file(MAKE_DIRECTORY "${GMAN_ATTRIBUTESCOPY_WORKDIR}")

add_test(NAME attributescopy
  COMMAND gman_attributescopy $<TARGET_FILE:gman_cli>
  WORKING_DIRECTORY "${GMAN_ATTRIBUTESCOPY_WORKDIR}")
set_tests_properties(attributescopy PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# GMANAttributes keeps the Bound and Detail boxes apart: getBound and
# getDetail each return the box their own setter stored.
add_executable(gman_attributesdetail attributesdetail_test.cpp)
target_link_libraries(gman_attributesdetail PRIVATE gman)

add_test(NAME attributesdetail COMMAND gman_attributesdetail)
set_tests_properties(attributesdetail PROPERTIES
  LABELS unit)

# Guards against the PNG output driver segfaulting: a read-side libpng
# call on a write struct, a mis-sized pixel buffer, or a loop that only
# ever writes column 0; and against PNG colour that is not straight alpha,
# whose colour times its alpha must reconstruct the premultiplied colour a
# TIFF of the same scene holds. The binary needs libpng to link, so it stays
# guarded; the test itself registers unconditionally so a build without
# libpng reports the gap as Skipped rather than making the PNG driver
# invisible to ctest.
if(GMAN_WITH_PNG)
  add_executable(gman_pngdriver pngdriver_test.cpp)
  target_link_libraries(gman_pngdriver PRIVATE gman gman_internal_headers PNG::PNG TIFF::TIFF)

  set(GMAN_PNGDRIVER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/pngdriver-run")
  file(MAKE_DIRECTORY "${GMAN_PNGDRIVER_WORKDIR}")

  set(GMAN_PNGDRIVER_COMMAND gman_pngdriver $<TARGET_FILE:gman_cli>)
else()
  set(GMAN_PNGDRIVER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}")
  set(GMAN_PNGDRIVER_COMMAND sh -c "exit 77")
endif()

add_test(NAME pngdriver
  COMMAND ${GMAN_PNGDRIVER_COMMAND}
  WORKING_DIRECTORY "${GMAN_PNGDRIVER_WORKDIR}")
set_tests_properties(pngdriver PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration
  SKIP_RETURN_CODE 77)

# Guards against .jpg/.jpeg having no Display extension dispatch branch,
# which would leave newOutput null and RiWorldEnd dereferencing it
# unconditionally. The binary needs libjpeg to link, so it stays guarded;
# the test itself registers unconditionally so a build without libjpeg
# reports the gap as Skipped rather than making the JPEG driver invisible
# to ctest.
if(GMAN_WITH_JPEG)
  add_executable(gman_jpegdriver jpegdriver_test.cpp)
  target_link_libraries(gman_jpegdriver PRIVATE gman JPEG::JPEG TIFF::TIFF)

  set(GMAN_JPEGDRIVER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/jpegdriver-run")
  file(MAKE_DIRECTORY "${GMAN_JPEGDRIVER_WORKDIR}")

  set(GMAN_JPEGDRIVER_COMMAND gman_jpegdriver $<TARGET_FILE:gman_cli>)
else()
  set(GMAN_JPEGDRIVER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}")
  set(GMAN_JPEGDRIVER_COMMAND sh -c "exit 77")
endif()

add_test(NAME jpegdriver
  COMMAND ${GMAN_JPEGDRIVER_COMMAND}
  WORKING_DIRECTORY "${GMAN_JPEGDRIVER_WORKDIR}")
set_tests_properties(jpegdriver PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration
  SKIP_RETURN_CODE 77)

if(GMAN_WITH_EXR)
  add_executable(gman_exrdriver exrdriver_test.cpp)
  target_link_libraries(gman_exrdriver PRIVATE gman gman_internal_headers OpenEXR::OpenEXR)
  add_dependencies(gman_exrdriver gman_background gman_matte gman_zbuffer)

  set(GMAN_EXRDRIVER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/exrdriver-run")
  file(MAKE_DIRECTORY "${GMAN_EXRDRIVER_WORKDIR}")

  set(GMAN_EXRDRIVER_COMMAND gman_exrdriver $<TARGET_FILE:gman_cli> "${CMAKE_CURRENT_SOURCE_DIR}/rib")
else()
  set(GMAN_EXRDRIVER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}")
  set(GMAN_EXRDRIVER_COMMAND sh -c "exit 77")
endif()

add_test(NAME exrdriver
  COMMAND ${GMAN_EXRDRIVER_COMMAND}
  WORKING_DIRECTORY "${GMAN_EXRDRIVER_WORKDIR}")
set_tests_properties(exrdriver PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration
  SKIP_RETURN_CODE 77)

# The driver table's own contract: gman --version lists exactly the
# drivers this configure actually compiled, in table order.
set(GMAN_EXPECTED_DRIVERS "tiff pnm")
if(GMAN_WITH_PNG)
  string(APPEND GMAN_EXPECTED_DRIVERS " png")
endif()
if(GMAN_WITH_JPEG)
  string(APPEND GMAN_EXPECTED_DRIVERS " jpeg")
endif()
if(GMAN_WITH_EXR)
  string(APPEND GMAN_EXPECTED_DRIVERS " exr")
endif()

add_executable(gman_filedrivers filedrivers_test.cpp)
target_link_libraries(gman_filedrivers PRIVATE gman gman_internal_headers)

set(GMAN_FILEDRIVERS_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/filedrivers-run")
file(MAKE_DIRECTORY "${GMAN_FILEDRIVERS_WORKDIR}")

add_test(NAME filedrivers
  COMMAND gman_filedrivers $<TARGET_FILE:gman_cli> "${GMAN_EXPECTED_DRIVERS}"
  WORKING_DIRECTORY "${GMAN_FILEDRIVERS_WORKDIR}")
set_tests_properties(filedrivers PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# Pins gman's one-line startup banner against a version-bump regression.
add_executable(gman_banner banner_test.cpp)
target_link_libraries(gman_banner PRIVATE gman)

set(GMAN_BANNER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/banner-run")
file(MAKE_DIRECTORY "${GMAN_BANNER_WORKDIR}")

add_test(NAME banner
  COMMAND gman_banner $<TARGET_FILE:gman_cli>
                       "${CMAKE_CURRENT_SOURCE_DIR}/rib/sphere.rib"
                       "${PROJECT_VERSION}"
  WORKING_DIRECTORY "${GMAN_BANNER_WORKDIR}")
set_tests_properties(banner PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

add_executable(gman_commandline commandline_test.cpp)
target_link_libraries(gman_commandline PRIVATE gman_commandline_module)

add_test(NAME commandline COMMAND gman_commandline)
set_tests_properties(commandline PROPERTIES
  LABELS unit)

add_executable(gman_commandlinerun commandlinerun_test.cpp)
target_link_libraries(gman_commandlinerun PRIVATE gman_commandline_module)
set(GMAN_COMMANDLINERUN_RENDERERS)
if(GMAN_BUILD_PATHTRACER)
  add_dependencies(gman_commandlinerun gman_pathtracer)
  set(GMAN_COMMANDLINERUN_RENDERERS gmanpathtracer)
endif()

set(GMAN_COMMANDLINERUN_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/commandlinerun-run")
file(MAKE_DIRECTORY "${GMAN_COMMANDLINERUN_WORKDIR}")

add_test(NAME commandlinerun
  COMMAND gman_commandlinerun $<TARGET_FILE:gman_cli>
                              "${CMAKE_CURRENT_SOURCE_DIR}/rib/sphere.rib"
                              ${GMAN_COMMANDLINERUN_RENDERERS}
  WORKING_DIRECTORY "${GMAN_COMMANDLINERUN_WORKDIR}")
set_tests_properties(commandlinerun PROPERTIES
  ENVIRONMENT "${GMAN_PHASE2_ENV}"
  LABELS integration)

add_executable(gman_scenefailure scenefailure_test.cpp)
add_dependencies(gman_scenefailure gman_zbuffer)

set(GMAN_SCENEFAILURE_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/scenefailure-run")
file(MAKE_DIRECTORY "${GMAN_SCENEFAILURE_WORKDIR}")

add_test(NAME scenefailure
  COMMAND gman_scenefailure $<TARGET_FILE:gman_cli>
  WORKING_DIRECTORY "${GMAN_SCENEFAILURE_WORKDIR}")
set_tests_properties(scenefailure PROPERTIES
  ENVIRONMENT "${GMAN_PHASE2_ENV}"
  LABELS integration)

# A known but disabled driver's extension must fail loudly (RIE_BADFILE,
# naming the missing library), not silently. Registered unconditionally
# and always compiled -- it reads which drivers exist from gman --version
# at runtime instead of a compile-time #ifdef, so it runs unchanged across
# the ON, OFF and mixed configurations. It exercises each driver the build
# left out, so the default configure runs the EXR case and drivers-off runs
# all three; with every optional driver enabled there is nothing disabled to
# exercise, so it self-skips (exit 77).
add_executable(gman_displaydisabled displaydisabled_test.cpp)
target_link_libraries(gman_displaydisabled PRIVATE gman)

set(GMAN_DISPLAYDISABLED_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/displaydisabled-run")
file(MAKE_DIRECTORY "${GMAN_DISPLAYDISABLED_WORKDIR}")

add_test(NAME displaydisabled
  COMMAND gman_displaydisabled $<TARGET_FILE:gman_cli>
                                "${CMAKE_CURRENT_SOURCE_DIR}/rib"
  WORKING_DIRECTORY "${GMAN_DISPLAYDISABLED_WORKDIR}")
set_tests_properties(displaydisabled PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration
  SKIP_RETURN_CODE 77)

# Guards against CropWindow truncating from the origin instead of
# cropping -- rasterization must offset by the crop rectangle's own
# origin.
add_executable(gman_cropwindow cropwindow_test.cpp)
target_link_libraries(gman_cropwindow PRIVATE gman TIFF::TIFF)

set(GMAN_CROPWINDOW_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/cropwindow-run")
file(MAKE_DIRECTORY "${GMAN_CROPWINDOW_WORKDIR}")

add_test(NAME cropwindow
  COMMAND gman_cropwindow $<TARGET_FILE:gman_cli>
  WORKING_DIRECTORY "${GMAN_CROPWINDOW_WORKDIR}")
set_tests_properties(cropwindow PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# Guards against orthographic ignoring RiScreenWindow and hard-clipping
# at camera-space x=+-1. GMANPolygonClipper::clip rebuilds its side
# planes from the screen window for both projections -- see the
# perspective analogue in gmanpolygonclipper.cpp.
add_executable(gman_orthowindow orthowindow_test.cpp)
target_link_libraries(gman_orthowindow PRIVATE gman TIFF::TIFF)

set(GMAN_ORTHOWINDOW_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/orthowindow-run")
file(MAKE_DIRECTORY "${GMAN_ORTHOWINDOW_WORKDIR}")

add_test(NAME orthowindow
  COMMAND gman_orthowindow $<TARGET_FILE:gman_cli>
  WORKING_DIRECTORY "${GMAN_ORTHOWINDOW_WORKDIR}")
set_tests_properties(orthowindow PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# Pins gmanrasterprimitivefactory.cpp's pieceCount: one polygon edge's
# divisions, ceil(L / sqrt(rate)), L the edge's own raster-space length and rate
# the larger of ShadingRate and one sample's area. See
# tests/polygondicecount_test.cpp.
add_executable(gman_polygondicecount polygondicecount_test.cpp)
target_link_libraries(gman_polygondicecount PRIVATE gman gman_raster gman_internal_headers)
add_test(NAME polygondicecount COMMAND gman_polygondicecount)
# getRSPolygonMesh falls back to dlopen'ing "libmatte.so" when no RiSurface
# is set -- triangulation's own comment, same lookup.
set_tests_properties(polygondicecount PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# Two triangles that share an edge put the same vertices on it, and a triangle
# of any three edge counts dices to a conforming tessellation. See
# tests/polygonedgedicing_test.cpp.
add_executable(gman_polygonedgedicing polygonedgedicing_test.cpp)
target_link_libraries(gman_polygonedgedicing PRIVATE gman gman_raster gman_internal_headers TIFF::TIFF)
add_dependencies(gman_polygonedgedicing gman_matte gman_paintedplastic)

set(GMAN_POLYGONEDGEDICING_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/polygonedgedicing-run")
file(MAKE_DIRECTORY "${GMAN_POLYGONEDGEDICING_WORKDIR}")

add_test(NAME polygonedgedicing
  COMMAND gman_polygonedgedicing
  WORKING_DIRECTORY "${GMAN_POLYGONEDGEDICING_WORKDIR}")
set_tests_properties(polygonedgedicing PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# The facets a polygon is diced into follow the pixels it covers and close it.
# See tests/polygonrows_test.cpp.
add_executable(gman_polygonrows polygonrows_test.cpp)
target_link_libraries(gman_polygonrows PRIVATE gman gman_raster gman_internal_headers TIFF::TIFF)
add_dependencies(gman_polygonrows gman_matte gman_paintedplastic)

set(GMAN_POLYGONROWS_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/polygonrows-run")
file(MAKE_DIRECTORY "${GMAN_POLYGONROWS_WORKDIR}")

add_test(NAME polygonrows
  COMMAND gman_polygonrows
  WORKING_DIRECTORY "${GMAN_POLYGONROWS_WORKDIR}")
set_tests_properties(polygonrows PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# A textured polygon of any size looks in the z-buffer as it does in the ray
# tracer. See tests/zbufferdetail_test.cpp.
if(GMAN_BUILD_RAYTRACER)
  add_executable(gman_zbufferdetail zbufferdetail_test.cpp)
  target_link_libraries(gman_zbufferdetail PRIVATE gman TIFF::TIFF)

  set(GMAN_ZBUFFERDETAIL_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/zbufferdetail-run")
  file(MAKE_DIRECTORY "${GMAN_ZBUFFERDETAIL_WORKDIR}")

  add_test(NAME zbufferdetail
    COMMAND gman_zbufferdetail $<TARGET_FILE:gman_cli> "${CMAKE_SOURCE_DIR}/samples"
    WORKING_DIRECTORY "${GMAN_ZBUFFERDETAIL_WORKDIR}")
  set_tests_properties(zbufferdetail PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# A texture finer than a pixel looks in the z-buffer, the ray tracer and the
# path tracer as it does in the finely sampled ray tracer. See
# tests/textureaveraging_test.cpp.
if(GMAN_BUILD_RAYTRACER AND GMAN_BUILD_PATHTRACER)
  add_executable(gman_textureaveraging textureaveraging_test.cpp)
  target_link_libraries(gman_textureaveraging PRIVATE gman TIFF::TIFF)

  set(GMAN_TEXTUREAVERAGING_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/textureaveraging-run")
  file(MAKE_DIRECTORY "${GMAN_TEXTUREAVERAGING_WORKDIR}")

  add_test(NAME textureaveraging
    COMMAND gman_textureaveraging $<TARGET_FILE:gman_cli>
    WORKING_DIRECTORY "${GMAN_TEXTUREAVERAGING_WORKDIR}")
  set_tests_properties(textureaveraging PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# Which ray of the ray tracer and the path tracer carries which width to a
# texture: camera rays, the walks of their shadow rays, what trace() and a
# gather meet and what a path meets after it scatters. Loads no plugin. See
# tests/tracertexturearea_test.cpp.
add_executable(gman_tracertexturearea tracertexturearea_test.cpp)
target_link_libraries(gman_tracertexturearea PRIVATE gman gman_internal_headers gman_raytracer_objects
  gman_pathtracer_objects TIFF::TIFF)

set(GMAN_TRACERTEXTUREAREA_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/tracertexturearea-run")
file(MAKE_DIRECTORY "${GMAN_TRACERTEXTUREAREA_WORKDIR}")

add_test(NAME tracertexturearea
  COMMAND gman_tracertexturearea
  WORKING_DIRECTORY "${GMAN_TRACERTEXTUREAREA_WORKDIR}")
set_tests_properties(tracertexturearea PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# The facets a patch or quadric is diced into close it, lie on it and are
# bounded by the picture. See tests/curveddicing_test.cpp.
add_executable(gman_curveddicing curveddicing_test.cpp)
target_link_libraries(gman_curveddicing PRIVATE gman gman_raster)
add_dependencies(gman_curveddicing gman_matte)

add_test(NAME curveddicing COMMAND gman_curveddicing)
set_tests_properties(curveddicing PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# The fov warning fires once per RiWorldBegin regardless of polygon count: a
# two-Polygon perspective scene with no fov prints "FOV not set" exactly
# once. See tests/polygonfovwarning_test.cpp.
add_executable(gman_polygonfovwarning polygonfovwarning_test.cpp)
target_link_libraries(gman_polygonfovwarning PRIVATE gman)

set(GMAN_POLYGONFOVWARNING_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/polygonfovwarning-run")
file(MAKE_DIRECTORY "${GMAN_POLYGONFOVWARNING_WORKDIR}")

add_test(NAME polygonfovwarning
  COMMAND gman_polygonfovwarning $<TARGET_FILE:gman_cli>
                                 "${CMAKE_CURRENT_SOURCE_DIR}/rib"
  WORKING_DIRECTORY "${GMAN_POLYGONFOVWARNING_WORKDIR}")
set_tests_properties(polygonfovwarning PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# resolveViewingSystemInputs resolves "fov" through the same dictionary
# RiProjectionV's own parameter list used: a Declare'd "fov" prints no
# "FOV not set" and renders at the value the RIB set, not 90. See
# tests/declaredfov_test.cpp.
add_executable(gman_declaredfov declaredfov_test.cpp)
target_link_libraries(gman_declaredfov PRIVATE gman TIFF::TIFF)

set(GMAN_DECLAREDFOV_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/declaredfov-run")
file(MAKE_DIRECTORY "${GMAN_DECLAREDFOV_WORKDIR}")

add_test(NAME declaredfov
  COMMAND gman_declaredfov $<TARGET_FILE:gman_cli>
                           "${CMAKE_CURRENT_SOURCE_DIR}/rib"
  WORKING_DIRECTORY "${GMAN_DECLAREDFOV_WORKDIR}")
set_tests_properties(declaredfov PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# The actual gate: tests/rib/polygon.rib renders a convex pentagon whose
# raster coverage and shaded colour both match an analytically computed
# region and value.
add_executable(gman_polygon polygon_test.cpp)
target_link_libraries(gman_polygon PRIVATE gman gman_raster TIFF::TIFF gman_internal_headers)

set(GMAN_POLYGON_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/polygon-run")
file(MAKE_DIRECTORY "${GMAN_POLYGON_WORKDIR}")

add_test(NAME polygon
  COMMAND gman_polygon $<TARGET_FILE:gman_cli>
                       "${CMAKE_CURRENT_SOURCE_DIR}/rib"
  WORKING_DIRECTORY "${GMAN_POLYGON_WORKDIR}")
set_tests_properties(polygon PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# 0.7: the sample buffer and pixel filtering. testSupersamplingEdge is the
# falsification proof (1x1 vs 4x4 PixelSamples on the same hard edge);
# testPixelFilterDiffers needs RiPixelFilter's RIB wiring to be real.
add_executable(gman_samplebuffer samplebuffer_test.cpp)
target_link_libraries(gman_samplebuffer PRIVATE gman TIFF::TIFF)

set(GMAN_SAMPLEBUFFER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/samplebuffer-run")
file(MAKE_DIRECTORY "${GMAN_SAMPLEBUFFER_WORKDIR}")

add_test(NAME samplebuffer
  COMMAND gman_samplebuffer $<TARGET_FILE:gman_cli>
  WORKING_DIRECTORY "${GMAN_SAMPLEBUFFER_WORKDIR}")
set_tests_properties(samplebuffer PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# GMANSampleBuffer::resolve writes colour unclamped, alpha clamped to
# [0, 1]: a single above-1 sample passes through bit-equal, and a step
# edge under a negative-lobe kernel both undershoots and overshoots in
# colour while alpha stays in range. Drives GMANSampleBuffer and
# GMANFrameBuffer directly, no gman binary.
add_executable(gman_resolvehdr resolvehdr_test.cpp)
target_link_libraries(gman_resolvehdr PRIVATE gman)

add_test(NAME resolvehdr COMMAND gman_resolvehdr)
set_tests_properties(resolvehdr PROPERTIES
  LABELS unit)

# A flat, fully-covered matte plane samples 1.6 -- above 1 -- so Exposure
# below 1 must recover it rather than dim a clipped 1. Both renderers
# write the same TIFF names, so each gets its own WORKING_DIRECTORY.
add_executable(gman_exposurerecovery exposurerecovery_test.cpp)
target_link_libraries(gman_exposurerecovery PRIVATE gman TIFF::TIFF)
add_dependencies(gman_exposurerecovery gman_zbuffer gman_matte)

set(GMAN_EXPOSURERECOVERY_ZBUFFER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/exposurerecovery-zbuffer-run")
file(MAKE_DIRECTORY "${GMAN_EXPOSURERECOVERY_ZBUFFER_WORKDIR}")

add_test(NAME exposurerecovery_zbuffer
  COMMAND gman_exposurerecovery $<TARGET_FILE:gman_cli>
                                "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                                gmanzbuffer
  WORKING_DIRECTORY "${GMAN_EXPOSURERECOVERY_ZBUFFER_WORKDIR}")
set_tests_properties(exposurerecovery_zbuffer PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

if(GMAN_BUILD_RAYTRACER)
  add_dependencies(gman_exposurerecovery gman_raytracer)

  set(GMAN_EXPOSURERECOVERY_RAYTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/exposurerecovery-raytracer-run")
  file(MAKE_DIRECTORY "${GMAN_EXPOSURERECOVERY_RAYTRACER_WORKDIR}")

  add_test(NAME exposurerecovery_raytracer
    COMMAND gman_exposurerecovery $<TARGET_FILE:gman_cli>
                                  "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                                  gmanraytracer
    WORKING_DIRECTORY "${GMAN_EXPOSURERECOVERY_RAYTRACER_WORKDIR}")
  set_tests_properties(exposurerecovery_raytracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# gman::sampleCentre: the raster centre of one sample, and the deleted
# (T, U, V) overload that keeps a non-int argument from truncating
# silently, pinned at compile time via a requires-expression.
add_executable(gman_samplecentre samplecentre_test.cpp)
target_link_libraries(gman_samplecentre PRIVATE gman)

add_test(NAME samplecentre COMMAND gman_samplecentre)
set_tests_properties(samplecentre PROPERTIES
  LABELS unit)

# Perspective clipping honours RiScreenWindow, not the canonical +-1 NDC
# cube: tests/rib/wideframe.rib's rectangle spans a wide, non-square
# frame's default aspect-derived window.
add_executable(gman_wideframe wideframe_test.cpp)
target_link_libraries(gman_wideframe PRIVATE gman TIFF::TIFF)

set(GMAN_WIDEFRAME_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/wideframe-run")
file(MAKE_DIRECTORY "${GMAN_WIDEFRAME_WORKDIR}")

add_test(NAME wideframe
  COMMAND gman_wideframe $<TARGET_FILE:gman_cli>
                         "${CMAKE_CURRENT_SOURCE_DIR}/rib/wideframe.rib"
  WORKING_DIRECTORY "${GMAN_WIDEFRAME_WORKDIR}")
set_tests_properties(wideframe PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# A wall crossing the frame edge shades as it does unclipped:
# tests/rib/clipframe_narrow.rib's left columns against the same pixels of
# tests/rib/clipframe_wide.rib, a frame whose own clip edge lies beyond them.
add_executable(gman_clipframeshading clipframeshading_test.cpp)
target_link_libraries(gman_clipframeshading PRIVATE gman TIFF::TIFF)

set(GMAN_CLIPFRAMESHADING_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/clipframeshading-run")
file(MAKE_DIRECTORY "${GMAN_CLIPFRAMESHADING_WORKDIR}")

add_test(NAME clipframeshading
  COMMAND gman_clipframeshading $<TARGET_FILE:gman_cli>
                                "${CMAKE_CURRENT_SOURCE_DIR}/rib/clipframe_narrow.rib"
                                "${CMAKE_CURRENT_SOURCE_DIR}/rib/clipframe_wide.rib"
  WORKING_DIRECTORY "${GMAN_CLIPFRAMESHADING_WORKDIR}")
set_tests_properties(clipframeshading PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# The texture registry (gmantexture.h), the texture() shadeop and
# gman::makeTexture: direct sampler and writer assertions, tests/rib/texture.rib
# (a paintedplastic Patch read back for its four quadrants' colours) and
# tests/rib/maketexture_wrap.rib (the same, through a MakeTexture request).
add_executable(gman_texture texture_test.cpp)
target_link_libraries(gman_texture PRIVATE gman TIFF::TIFF gman_internal_headers)

set(GMAN_TEXTURE_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/texture-run")
file(MAKE_DIRECTORY "${GMAN_TEXTURE_WORKDIR}")

add_test(NAME texture
  COMMAND gman_texture $<TARGET_FILE:gman_cli>
                        "${CMAKE_CURRENT_SOURCE_DIR}/rib"
  WORKING_DIRECTORY "${GMAN_TEXTURE_WORKDIR}")
set_tests_properties(texture PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# texture() under a published area, the Option "texture" "float width" and the
# width of a sample. See tests/texturearea_test.cpp.
add_executable(gman_texturearea texturearea_test.cpp)
target_link_libraries(gman_texturearea PRIVATE gman TIFF::TIFF gman_internal_headers)

set(GMAN_TEXTUREAREA_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/texturearea-run")
file(MAKE_DIRECTORY "${GMAN_TEXTUREAREA_WORKDIR}")

add_test(NAME texturearea
  COMMAND gman_texturearea
  WORKING_DIRECTORY "${GMAN_TEXTUREAREA_WORKDIR}")
set_tests_properties(texturearea PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# The texture registry: one decode per name, forget and clear, independent
# registries, one warning per missing name, a hundred paintedplastic shaders
# sharing one decode and each texture parameter of paintedplastic and
# shinymetal resolving through the registry its shader is built on. See
# tests/textureregistry_test.cpp.
add_executable(gman_textureregistry textureregistry_test.cpp)
target_link_libraries(gman_textureregistry PRIVATE gman TIFF::TIFF gman_internal_headers)
add_dependencies(gman_textureregistry gman_paintedplastic gman_shinymetal)

set(GMAN_TEXTUREREGISTRY_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/textureregistry-run")
file(MAKE_DIRECTORY "${GMAN_TEXTUREREGISTRY_WORKDIR}")

add_test(NAME textureregistry
  COMMAND gman_textureregistry
  WORKING_DIRECTORY "${GMAN_TEXTUREREGISTRY_WORKDIR}")
set_tests_properties(textureregistry PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# A texture lookup at a non-finite s or t answers NaN, and at a finite
# coordinate beyond RtInt's range the texel its wrap mode defines. See
# tests/texturenonfinite_test.cpp.
add_executable(gman_texturenonfinite texturenonfinite_test.cpp)
target_link_libraries(gman_texturenonfinite PRIVATE gman TIFF::TIFF gman_internal_headers)

set(GMAN_TEXTURENONFINITE_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/texturenonfinite-run")
file(MAKE_DIRECTORY "${GMAN_TEXTURENONFINITE_WORKDIR}")

add_test(NAME texturenonfinite COMMAND gman_texturenonfinite
  WORKING_DIRECTORY "${GMAN_TEXTURENONFINITE_WORKDIR}")
set_tests_properties(texturenonfinite PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# RiPixelFilter ignores a NaN or infinite width, and GMANSampleBuffer::resolve
# stays defined at any width. See tests/pixelfilternonfinite_test.cpp.
add_executable(gman_pixelfilternonfinite pixelfilternonfinite_test.cpp)
target_link_libraries(gman_pixelfilternonfinite PRIVATE gman gman_internal_headers)

add_test(NAME pixelfilternonfinite COMMAND gman_pixelfilternonfinite)
set_tests_properties(pixelfilternonfinite PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# RiFrameAspectRatio ignores a NaN or infinite ratio, getRasterInfo converts
# every size and crop bound defined, and the sample buffer refuses a sample
# extent past int's range. See tests/frameaspectnonfinite_test.cpp.
add_executable(gman_frameaspectnonfinite frameaspectnonfinite_test.cpp)
target_link_libraries(gman_frameaspectnonfinite PRIVATE gman gman_internal_headers)

add_test(NAME frameaspectnonfinite COMMAND gman_frameaspectnonfinite)
set_tests_properties(frameaspectnonfinite PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# getRasterInfo gives a Format with no FrameAspectRatio its own size, portrait
# or landscape, and rounds the side an explicit FrameAspectRatio computes. See
# tests/rasterinfo_test.cpp.
add_executable(gman_rasterinfo rasterinfo_test.cpp)
target_link_libraries(gman_rasterinfo PRIVATE gman gman_internal_headers)

add_test(NAME rasterinfo COMMAND gman_rasterinfo)
set_tests_properties(rasterinfo PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# GMANOptions::setPixelSamples stores a rounded count in [1, 16] and a NaN as
# 1, whether the count comes through RiPixelSamples or straight into the
# setter. See tests/pixelsamplesnonfinite_test.cpp.
add_executable(gman_pixelsamplesnonfinite pixelsamplesnonfinite_test.cpp)
target_link_libraries(gman_pixelsamplesnonfinite PRIVATE gman gman_internal_headers)

add_test(NAME pixelsamplesnonfinite COMMAND gman_pixelsamplesnonfinite)
set_tests_properties(pixelsamplesnonfinite PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# gman::shade and gman::albedo read a NaN or infinite channel of a shader's
# answer as 0. See tests/shadingnonfinite_test.cpp.
add_executable(gman_shadingnonfinite shadingnonfinite_test.cpp)
target_link_libraries(gman_shadingnonfinite PRIVATE gman gman_internal_headers)

add_test(NAME shadingnonfinite COMMAND gman_shadingnonfinite)
set_tests_properties(shadingnonfinite PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# gman::shadowStart, the rule for where a shadow ray leaves a surface point,
# exact in each of its cases, and the start gman::shade hands its occluder,
# whose answer it returns. See tests/shadowstart_test.cpp.
add_executable(gman_shadowstart shadowstart_test.cpp)
target_link_libraries(gman_shadowstart PRIVATE gman gman_internal_headers)

add_test(NAME shadowstart COMMAND gman_shadowstart)
set_tests_properties(shadowstart PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# gman::shadeWithBSDF fills one env, runs computeCi, computeOi and bsdf once
# each, and answers nothing for a shader that does not define its BSDF; such a
# shader alone gets the lights from gman::bsdf and gman::opacity. See
# tests/shadewithbsdf_test.cpp.
add_executable(gman_shadewithbsdf shadewithbsdf_test.cpp)
target_link_libraries(gman_shadewithbsdf PRIVATE gman gman_internal_headers)

add_test(NAME shadewithbsdf COMMAND gman_shadewithbsdf)
set_tests_properties(shadewithbsdf PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# gman::runImager hands the imager a Ci with every channel finite. See
# tests/imagernonfinite_test.cpp.
add_executable(gman_imagernonfinite imagernonfinite_test.cpp)
target_link_libraries(gman_imagernonfinite PRIVATE gman gman_internal_headers)

add_test(NAME imagernonfinite COMMAND gman_imagernonfinite)
set_tests_properties(imagernonfinite PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# GMANSampleBuffer resolves a NaN coverage to 1 and passes a finite coverage
# clamped to [0, 1] as before. See tests/samplebuffernonfinite_test.cpp.
add_executable(gman_samplebuffernonfinite samplebuffernonfinite_test.cpp)
target_link_libraries(gman_samplebuffernonfinite PRIVATE gman gman_internal_headers)

add_test(NAME samplebuffernonfinite COMMAND gman_samplebuffernonfinite)
set_tests_properties(samplebuffernonfinite PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# GMANSampleBuffer composites the partly opaque fragments of a sample over its opaque surface at resolve.
# See tests/samplebuffercomposite_test.cpp.
add_executable(gman_samplebuffercomposite samplebuffercomposite_test.cpp)
target_link_libraries(gman_samplebuffercomposite PRIVATE gman gman_internal_headers)

add_test(NAME samplebuffercomposite COMMAND gman_samplebuffercomposite)
set_tests_properties(samplebuffercomposite PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# gman::composeBehind and the colour helpers beside it, tested directly. See tests/composite_test.cpp.
add_executable(gman_composite composite_test.cpp)
target_link_libraries(gman_composite PRIVATE gman gman_internal_headers)

add_test(NAME composite COMMAND gman_composite)
set_tests_properties(composite PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# RiFormat ignores a NaN or infinite pixel aspect ratio. See
# tests/formatnonfinite_test.cpp.
add_executable(gman_formatnonfinite formatnonfinite_test.cpp)
target_link_libraries(gman_formatnonfinite PRIVATE gman gman_internal_headers)

add_test(NAME formatnonfinite COMMAND gman_formatnonfinite)
set_tests_properties(formatnonfinite PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# RiExposure ignores a NaN or infinite gain or gamma. See
# tests/exposurenonfinite_test.cpp.
add_executable(gman_exposurenonfinite exposurenonfinite_test.cpp)
target_link_libraries(gman_exposurenonfinite PRIVATE gman gman_internal_headers)

add_test(NAME exposurenonfinite COMMAND gman_exposurenonfinite)
set_tests_properties(exposurenonfinite PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# GMANRadiosityMesh converts a polygon's extent over the maximum edge length
# into a cell count, and a hit's position into a cell, defined at any size. See
# tests/radiositynonfinite_test.cpp.
add_executable(gman_radiositynonfinite radiositynonfinite_test.cpp)
target_link_libraries(gman_radiositynonfinite PRIVATE gman_radiosity_objects)

add_test(NAME radiositynonfinite COMMAND gman_radiositynonfinite)
set_tests_properties(radiositynonfinite PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# The colour an imager returns replaces the pixel, a NaN or infinite channel
# read as 0. See tests/imageroutputnonfinite_test.cpp.
add_executable(gman_imageroutputnonfinite imageroutputnonfinite_test.cpp)
target_link_libraries(gman_imageroutputnonfinite PRIVATE gman gman_internal_headers)

add_test(NAME imageroutputnonfinite COMMAND gman_imageroutputnonfinite)
set_tests_properties(imageroutputnonfinite PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# RiRotate and RiSkew with an axis that has no direction: a zero or
# non-finite axis, or parallel Skew axes. Such a request sends one RIE_MATH
# report to the error handler and the transformation is unchanged; an axis of
# any length or scale gives the transformation of its unit axis. See
# tests/degenerateaxis_test.cpp.
add_executable(gman_degenerateaxis degenerateaxis_test.cpp)
target_link_libraries(gman_degenerateaxis PRIVATE gman gman_internal_headers)

add_test(NAME degenerateaxis COMMAND gman_degenerateaxis)
set_tests_properties(degenerateaxis PROPERTIES
  LABELS unit)

# Test-only surface shader answering a NaN or infinite Ci or Oi on request
# ("string ci", "string oi").
gman_add_plugin(gman_nonfinitesurface nonfinitesurface_test_plugin.cpp)
set_target_properties(gman_nonfinitesurface PROPERTIES OUTPUT_NAME "nonfinitesurface")

# One rule for coverage in every renderer: a surface whose Oi is NaN or +inf is
# opaque, and a NaN or infinite Ci shades black. See
# tests/coveragenonfinite_test.cpp.
add_executable(gman_coveragenonfinite coveragenonfinite_test.cpp)
target_link_libraries(gman_coveragenonfinite PRIVATE TIFF::TIFF)
add_dependencies(gman_coveragenonfinite gman_nonfinitesurface gman_zbuffer)

set(GMAN_COVERAGENONFINITE_ZBUFFER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/coveragenonfinite-zbuffer-run")
file(MAKE_DIRECTORY "${GMAN_COVERAGENONFINITE_ZBUFFER_WORKDIR}")

add_test(NAME coveragenonfinite_zbuffer
  COMMAND gman_coveragenonfinite $<TARGET_FILE:gman_cli> gmanzbuffer
  WORKING_DIRECTORY "${GMAN_COVERAGENONFINITE_ZBUFFER_WORKDIR}")
set_tests_properties(coveragenonfinite_zbuffer PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

if(GMAN_BUILD_RAYTRACER)
  add_dependencies(gman_coveragenonfinite gman_raytracer)

  set(GMAN_COVERAGENONFINITE_RAYTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/coveragenonfinite-raytracer-run")
  file(MAKE_DIRECTORY "${GMAN_COVERAGENONFINITE_RAYTRACER_WORKDIR}")

  add_test(NAME coveragenonfinite_raytracer
    COMMAND gman_coveragenonfinite $<TARGET_FILE:gman_cli> gmanraytracer
    WORKING_DIRECTORY "${GMAN_COVERAGENONFINITE_RAYTRACER_WORKDIR}")
  set_tests_properties(coveragenonfinite_raytracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

if(GMAN_BUILD_PATHTRACER)
  add_dependencies(gman_coveragenonfinite gman_pathtracer)

  set(GMAN_COVERAGENONFINITE_PATHTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/coveragenonfinite-pathtracer-run")
  file(MAKE_DIRECTORY "${GMAN_COVERAGENONFINITE_PATHTRACER_WORKDIR}")

  add_test(NAME coveragenonfinite_pathtracer
    COMMAND gman_coveragenonfinite $<TARGET_FILE:gman_cli> gmanpathtracer
    WORKING_DIRECTORY "${GMAN_COVERAGENONFINITE_PATHTRACER_WORKDIR}")
  set_tests_properties(coveragenonfinite_pathtracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# A ray renderer draws Patch and PatchMesh with the z-buffer's coverage, and
# the ray tracer with its flat colour where ambientlight alone lights the
# fixture. See tests/patchraycoverage_test.cpp.
add_executable(gman_patchraycoverage patchraycoverage_test.cpp)
target_link_libraries(gman_patchraycoverage PRIVATE gman TIFF::TIFF)
add_dependencies(gman_patchraycoverage gman_zbuffer gman_matte gman_plastic)

if(GMAN_BUILD_RAYTRACER)
  add_dependencies(gman_patchraycoverage gman_raytracer)

  set(GMAN_PATCHRAYCOVERAGE_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/patchraycoverage-run")
  file(MAKE_DIRECTORY "${GMAN_PATCHRAYCOVERAGE_WORKDIR}")

  add_test(NAME patchraycoverage
    COMMAND gman_patchraycoverage $<TARGET_FILE:gman_cli>
                                  "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                                  gmanraytracer
                                  patch_norender
                                  patch_bicubic
                                  patch_bilinear_twin
                                  patchmesh_bilinear
                                  patchmesh_bilinear_periodic
                                  patchmesh_bicubic
                                  patch_bicubic_curved
                                  patchmesh_bspline_tube
    WORKING_DIRECTORY "${GMAN_PATCHRAYCOVERAGE_WORKDIR}")
  set_tests_properties(patchraycoverage PROPERTIES
    ENVIRONMENT "${GMAN_PHASE2_ENV}"
    LABELS integration)
endif()

if(GMAN_BUILD_PATHTRACER)
  add_dependencies(gman_patchraycoverage gman_pathtracer)

  set(GMAN_PATCHPATHCOVERAGE_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/patchpathcoverage-run")
  file(MAKE_DIRECTORY "${GMAN_PATCHPATHCOVERAGE_WORKDIR}")

  add_test(NAME patchpathcoverage
    COMMAND gman_patchraycoverage $<TARGET_FILE:gman_cli>
                                  "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                                  gmanpathtracer
                                  patch_bicubic
                                  patch_bicubic_curved
                                  patchmesh_bspline_tube
    WORKING_DIRECTORY "${GMAN_PATCHPATHCOVERAGE_WORKDIR}")
  set_tests_properties(patchpathcoverage PROPERTIES
    ENVIRONMENT "${GMAN_PHASE2_ENV}"
    LABELS integration)
endif()

# 16-bit TIFF textures at full depth: RGB, greyscale and associated-alpha
# files sampled at v / 65535, a 16-bit file the reader can take only at 8 bits
# warning once, 8-bit files sampling as before, and makeTexture and
# makeLatLongEnvironment writing the picture's own depth. See
# tests/texture16_test.cpp.
add_executable(gman_texture16 texture16_test.cpp)
target_link_libraries(gman_texture16 PRIVATE gman TIFF::TIFF gman_internal_headers)

set(GMAN_TEXTURE16_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/texture16-run")
file(MAKE_DIRECTORY "${GMAN_TEXTURE16_WORKDIR}")

add_test(NAME texture16
  COMMAND gman_texture16
  WORKING_DIRECTORY "${GMAN_TEXTURE16_WORKDIR}")
set_tests_properties(texture16 PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# A texture wrap name matches without regard to ASCII case in makeTexture and in
# a texture file's recorded wrap tag. See tests/texturewrapcase_test.cpp.
add_executable(gman_texturewrapcase texturewrapcase_test.cpp)
target_link_libraries(gman_texturewrapcase PRIVATE gman TIFF::TIFF gman_internal_headers)

set(GMAN_TEXTUREWRAPCASE_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/texturewrapcase-run")
file(MAKE_DIRECTORY "${GMAN_TEXTUREWRAPCASE_WORKDIR}")

add_test(NAME texturewrapcase
  COMMAND gman_texturewrapcase
  WORKING_DIRECTORY "${GMAN_TEXTUREWRAPCASE_WORKDIR}")
set_tests_properties(texturewrapcase PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# paintedplastic's opacityname cuts a card out; the shadows of both renderers follow it.
add_executable(gman_textureopacity textureopacity_test.cpp)
target_link_libraries(gman_textureopacity PRIVATE gman TIFF::TIFF)
add_dependencies(gman_textureopacity gman_paintedplastic gman_matte)

if(GMAN_BUILD_RAYTRACER)
  add_dependencies(gman_textureopacity gman_raytracer)

  set(GMAN_TEXTUREOPACITY_RAYTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/textureopacity-raytracer-run")
  file(MAKE_DIRECTORY "${GMAN_TEXTUREOPACITY_RAYTRACER_WORKDIR}")

  add_test(NAME textureopacity_raytracer
    COMMAND gman_textureopacity $<TARGET_FILE:gman_cli>
                                "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                                gmanraytracer
    WORKING_DIRECTORY "${GMAN_TEXTUREOPACITY_RAYTRACER_WORKDIR}")
  set_tests_properties(textureopacity_raytracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

if(GMAN_BUILD_PATHTRACER)
  add_dependencies(gman_textureopacity gman_pathtracer)

  set(GMAN_TEXTUREOPACITY_PATHTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/textureopacity-pathtracer-run")
  file(MAKE_DIRECTORY "${GMAN_TEXTUREOPACITY_PATHTRACER_WORKDIR}")

  add_test(NAME textureopacity_pathtracer
    COMMAND gman_textureopacity $<TARGET_FILE:gman_cli>
                                "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                                gmanpathtracer
    WORKING_DIRECTORY "${GMAN_TEXTUREOPACITY_PATHTRACER_WORKDIR}")
  set_tests_properties(textureopacity_pathtracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# The ray tracer's shadows pass a clear glass slab by its dielectric's thin
# transmittance and a cut-out card by its opacity map, reading within a fixed
# tolerance of the path tracer's and at the predicted ratio of the unshadowed
# receiver. Needs both renderers. See tests/rayshadowtransmittance_test.cpp.
if(GMAN_BUILD_RAYTRACER AND GMAN_BUILD_PATHTRACER)
  add_executable(gman_rayshadowtransmittance rayshadowtransmittance_test.cpp)
  target_link_libraries(gman_rayshadowtransmittance PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_rayshadowtransmittance gman_raytracer gman_pathtracer gman_glass gman_matte
                   gman_paintedplastic)

  set(GMAN_RAYSHADOWTRANSMITTANCE_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/rayshadowtransmittance-run")
  file(MAKE_DIRECTORY "${GMAN_RAYSHADOWTRANSMITTANCE_WORKDIR}")

  add_test(NAME rayshadowtransmittance
    COMMAND gman_rayshadowtransmittance $<TARGET_FILE:gman_cli>
                                        "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_RAYSHADOWTRANSMITTANCE_WORKDIR}")
  set_tests_properties(rayshadowtransmittance PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# The ray tracer lights a matte wall from an area emitter as the path tracer
# does: on four direct-only fixtures (a sphere, a disk, a square polygon and
# the polygon behind a glass slab) its lit and penumbra block means agree with
# the path tracer's within a tolerance of four standard errors plus a bias
# budget, checked by rayarealight_statistical. Copies of the sphere fixture
# prove the draw-count option, checked by rayarealight. Needs both renderers.
# See tests/rayarealight_test.cpp.
if(GMAN_BUILD_RAYTRACER AND GMAN_BUILD_PATHTRACER)
  add_executable(gman_rayarealight rayarealight_test.cpp)
  target_link_libraries(gman_rayarealight PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_rayarealight gman_raytracer gman_pathtracer gman_matte gman_glass)

  set(GMAN_RAYAREALIGHT_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/rayarealight-run")
  file(MAKE_DIRECTORY "${GMAN_RAYAREALIGHT_WORKDIR}")

  add_test(NAME rayarealight
    COMMAND gman_rayarealight $<TARGET_FILE:gman_cli>
                              "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_RAYAREALIGHT_WORKDIR}")
  set_tests_properties(rayarealight PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)

  set(GMAN_RAYAREALIGHT_STATISTICAL_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/rayarealight-statistical-run")
  file(MAKE_DIRECTORY "${GMAN_RAYAREALIGHT_STATISTICAL_WORKDIR}")

  add_test(NAME rayarealight_statistical
    COMMAND gman_rayarealight $<TARGET_FILE:gman_cli>
                              "${CMAKE_CURRENT_SOURCE_DIR}/rib" --statistical
    WORKING_DIRECTORY "${GMAN_RAYAREALIGHT_STATISTICAL_WORKDIR}")
  set_tests_properties(rayarealight_statistical PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# The ray tracer's area-light noise near an emitter and far from it: on a
# matte sphere 0.3 above a large panel, disk or sphere the relative rms of a
# 16-draw render against a 1,024-draw one stays within 0.12, and on the panel,
# disk and sphere fixtures without their blocker that of a 4-draw render within
# 0.02. See tests/arealightnoise_test.cpp.
if(GMAN_BUILD_RAYTRACER)
  add_executable(gman_arealightnoise arealightnoise_test.cpp)
  target_link_libraries(gman_arealightnoise PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_arealightnoise gman_raytracer gman_matte)

  set(GMAN_AREALIGHTNOISE_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/arealightnoise-run")
  file(MAKE_DIRECTORY "${GMAN_AREALIGHTNOISE_WORKDIR}")

  add_test(NAME arealightnoise
    COMMAND gman_arealightnoise $<TARGET_FILE:gman_cli>
                                "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_AREALIGHTNOISE_WORKDIR}")
  set_tests_properties(arealightnoise PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# The ray tracer composites what lies behind a partly opaque surface that a
# glass or mirror ray reaches: on a panel of Opacity 0.5 seen through a glass
# slab and in a mirror, the ray tracer's block means agree with the path
# tracer's within 1.5% and read half of the bare twins'; an ambient-lit scene,
# under the ray tracer alone, reads its mirrored block at Kr times its direct
# block. The agreement with the path tracer runs as raycomposite_statistical.
# Needs both renderers. See tests/raycomposite_test.cpp.
if(GMAN_BUILD_RAYTRACER AND GMAN_BUILD_PATHTRACER)
  add_executable(gman_raycomposite raycomposite_test.cpp)
  target_link_libraries(gman_raycomposite PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_raycomposite gman_raytracer gman_pathtracer gman_matte gman_glass gman_mirror)

  set(GMAN_RAYCOMPOSITE_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/raycomposite-run")
  file(MAKE_DIRECTORY "${GMAN_RAYCOMPOSITE_WORKDIR}")

  add_test(NAME raycomposite
    COMMAND gman_raycomposite $<TARGET_FILE:gman_cli>
                              "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_RAYCOMPOSITE_WORKDIR}")
  set_tests_properties(raycomposite PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)

  set(GMAN_RAYCOMPOSITE_STATISTICAL_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/raycomposite-statistical-run")
  file(MAKE_DIRECTORY "${GMAN_RAYCOMPOSITE_STATISTICAL_WORKDIR}")

  add_test(NAME raycomposite_statistical
    COMMAND gman_raycomposite $<TARGET_FILE:gman_cli>
                              "${CMAKE_CURRENT_SOURCE_DIR}/rib" --statistical
    WORKING_DIRECTORY "${GMAN_RAYCOMPOSITE_STATISTICAL_WORKDIR}")
  set_tests_properties(raycomposite_statistical PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# Clear glass keeps the light behind it. Behind a glass case and down two slabs seen edge on, every pixel reads
# within 6% of its wall under the ray tracer and reads the wall under the path tracer, but for the few paths the
# thinner slab guides past vertex 64. Three panes read their closed form under both.
# Needs both renderers. See tests/tracedepth_test.cpp.
if(GMAN_BUILD_RAYTRACER AND GMAN_BUILD_PATHTRACER)
  add_executable(gman_tracedepth tracedepth_test.cpp)
  target_link_libraries(gman_tracedepth PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_tracedepth gman_raytracer gman_pathtracer gman_matte gman_glass)

  set(GMAN_TRACEDEPTH_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/tracedepth-run")
  file(MAKE_DIRECTORY "${GMAN_TRACEDEPTH_WORKDIR}")

  add_test(NAME tracedepth
    COMMAND gman_tracedepth $<TARGET_FILE:gman_cli>
                            "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_TRACEDEPTH_WORKDIR}")
  set_tests_properties(tracedepth PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# A smooth fold's terminator renders lit under both renderers, while every other blocker still shadows.
add_executable(gman_creasestreak creasestreak_test.cpp)
target_link_libraries(gman_creasestreak PRIVATE gman TIFF::TIFF)
add_dependencies(gman_creasestreak gman_matte)

if(GMAN_BUILD_RAYTRACER)
  add_dependencies(gman_creasestreak gman_raytracer)

  set(GMAN_CREASESTREAK_RAYTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/creasestreak-raytracer-run")
  file(MAKE_DIRECTORY "${GMAN_CREASESTREAK_RAYTRACER_WORKDIR}")

  add_test(NAME creasestreak_raytracer
    COMMAND gman_creasestreak $<TARGET_FILE:gman_cli>
                              "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                              gmanraytracer
    WORKING_DIRECTORY "${GMAN_CREASESTREAK_RAYTRACER_WORKDIR}")
  set_tests_properties(creasestreak_raytracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

if(GMAN_BUILD_PATHTRACER)
  add_dependencies(gman_creasestreak gman_pathtracer)

  set(GMAN_CREASESTREAK_PATHTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/creasestreak-pathtracer-run")
  file(MAKE_DIRECTORY "${GMAN_CREASESTREAK_PATHTRACER_WORKDIR}")

  add_test(NAME creasestreak_pathtracer
    COMMAND gman_creasestreak $<TARGET_FILE:gman_cli>
                              "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                              gmanpathtracer
    WORKING_DIRECTORY "${GMAN_CREASESTREAK_PATHTRACER_WORKDIR}")
  set_tests_properties(creasestreak_pathtracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# A cap's rim shadows the smooth sphere under it, and its lit band reads as the uncovered sphere's, under both renderers.
add_executable(gman_shadowlift shadowlift_test.cpp)
target_link_libraries(gman_shadowlift PRIVATE gman TIFF::TIFF)
add_dependencies(gman_shadowlift gman_matte)

if(GMAN_BUILD_RAYTRACER)
  add_dependencies(gman_shadowlift gman_raytracer)

  set(GMAN_SHADOWLIFT_RAYTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/shadowlift-raytracer-run")
  file(MAKE_DIRECTORY "${GMAN_SHADOWLIFT_RAYTRACER_WORKDIR}")

  add_test(NAME shadowlift_raytracer
    COMMAND gman_shadowlift $<TARGET_FILE:gman_cli>
                            "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                            gmanraytracer
    WORKING_DIRECTORY "${GMAN_SHADOWLIFT_RAYTRACER_WORKDIR}")
  set_tests_properties(shadowlift_raytracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

if(GMAN_BUILD_PATHTRACER)
  add_dependencies(gman_shadowlift gman_pathtracer)

  set(GMAN_SHADOWLIFT_PATHTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/shadowlift-pathtracer-run")
  file(MAKE_DIRECTORY "${GMAN_SHADOWLIFT_PATHTRACER_WORKDIR}")

  add_test(NAME shadowlift_pathtracer
    COMMAND gman_shadowlift $<TARGET_FILE:gman_cli>
                            "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                            gmanpathtracer
    WORKING_DIRECTORY "${GMAN_SHADOWLIFT_PATHTRACER_WORKDIR}")
  set_tests_properties(shadowlift_pathtracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# A shadow ray starts from the smooth-surface origin at or behind a facet's plane, from the hit above it and blends between.
add_executable(gman_smoothshadoworigin smoothshadoworigin_test.cpp)
target_link_libraries(gman_smoothshadoworigin PRIVATE gman)

add_test(NAME smoothshadoworigin COMMAND gman_smoothshadoworigin)
set_tests_properties(smoothshadoworigin PROPERTIES
  LABELS unit)

# A smooth prism's terminator renders lit, its back side stays lit and a wall still shadows it.
add_executable(gman_shadowterminator shadowterminator_test.cpp)
target_link_libraries(gman_shadowterminator PRIVATE gman TIFF::TIFF)
add_dependencies(gman_shadowterminator gman_matte)

if(GMAN_BUILD_RAYTRACER)
  add_dependencies(gman_shadowterminator gman_raytracer)

  set(GMAN_SHADOWTERMINATOR_RAYTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/shadowterminator-raytracer-run")
  file(MAKE_DIRECTORY "${GMAN_SHADOWTERMINATOR_RAYTRACER_WORKDIR}")

  add_test(NAME shadowterminator_raytracer
    COMMAND gman_shadowterminator $<TARGET_FILE:gman_cli>
                                  "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                                  gmanraytracer
    WORKING_DIRECTORY "${GMAN_SHADOWTERMINATOR_RAYTRACER_WORKDIR}")
  set_tests_properties(shadowterminator_raytracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

if(GMAN_BUILD_PATHTRACER)
  add_dependencies(gman_shadowterminator gman_pathtracer)

  set(GMAN_SHADOWTERMINATOR_PATHTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/shadowterminator-pathtracer-run")
  file(MAKE_DIRECTORY "${GMAN_SHADOWTERMINATOR_PATHTRACER_WORKDIR}")

  add_test(NAME shadowterminator_pathtracer
    COMMAND gman_shadowterminator $<TARGET_FILE:gman_cli>
                                  "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                                  gmanpathtracer
    WORKING_DIRECTORY "${GMAN_SHADOWTERMINATOR_PATHTRACER_WORKDIR}")
  set_tests_properties(shadowterminator_pathtracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# A polygon's per-vertex "N" shades it smoothly, wound either way, under the z-buffer and the ray tracer, and a hole's vertices take their own under the z-buffer.
add_executable(gman_zbuffervertexnormals zbuffervertexnormals_test.cpp)
target_link_libraries(gman_zbuffervertexnormals PRIVATE gman TIFF::TIFF)
add_dependencies(gman_zbuffervertexnormals gman_matte gman_zbuffer)

set(GMAN_ZBUFFERVERTEXNORMALS_ZBUFFER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/zbuffervertexnormals-zbuffer-run")
file(MAKE_DIRECTORY "${GMAN_ZBUFFERVERTEXNORMALS_ZBUFFER_WORKDIR}")

add_test(NAME zbuffervertexnormals_zbuffer
  COMMAND gman_zbuffervertexnormals $<TARGET_FILE:gman_cli>
                                    "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                                    gmanzbuffer
  WORKING_DIRECTORY "${GMAN_ZBUFFERVERTEXNORMALS_ZBUFFER_WORKDIR}")
set_tests_properties(zbuffervertexnormals_zbuffer PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

if(GMAN_BUILD_RAYTRACER)
  add_dependencies(gman_zbuffervertexnormals gman_raytracer)

  set(GMAN_ZBUFFERVERTEXNORMALS_RAYTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/zbuffervertexnormals-raytracer-run")
  file(MAKE_DIRECTORY "${GMAN_ZBUFFERVERTEXNORMALS_RAYTRACER_WORKDIR}")

  add_test(NAME zbuffervertexnormals_raytracer
    COMMAND gman_zbuffervertexnormals $<TARGET_FILE:gman_cli>
                                      "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                                      gmanraytracer
    WORKING_DIRECTORY "${GMAN_ZBUFFERVERTEXNORMALS_RAYTRACER_WORKDIR}")
  set_tests_properties(zbuffervertexnormals_raytracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# A partly opaque quad composites over the opaque quad behind it, in either draw order, under the z-buffer and the ray tracer.
add_executable(gman_zbuffercomposite zbuffercomposite_test.cpp)
target_link_libraries(gman_zbuffercomposite PRIVATE gman TIFF::TIFF)
add_dependencies(gman_zbuffercomposite gman_matte gman_zbuffer)

set(GMAN_ZBUFFERCOMPOSITE_ZBUFFER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/zbuffercomposite-zbuffer-run")
file(MAKE_DIRECTORY "${GMAN_ZBUFFERCOMPOSITE_ZBUFFER_WORKDIR}")

add_test(NAME zbuffercomposite_zbuffer
  COMMAND gman_zbuffercomposite $<TARGET_FILE:gman_cli>
                                "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                                gmanzbuffer
  WORKING_DIRECTORY "${GMAN_ZBUFFERCOMPOSITE_ZBUFFER_WORKDIR}")
set_tests_properties(zbuffercomposite_zbuffer PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

if(GMAN_BUILD_RAYTRACER)
  add_dependencies(gman_zbuffercomposite gman_raytracer)

  set(GMAN_ZBUFFERCOMPOSITE_RAYTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/zbuffercomposite-raytracer-run")
  file(MAKE_DIRECTORY "${GMAN_ZBUFFERCOMPOSITE_RAYTRACER_WORKDIR}")

  add_test(NAME zbuffercomposite_raytracer
    COMMAND gman_zbuffercomposite $<TARGET_FILE:gman_cli>
                                  "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                                  gmanraytracer
    WORKING_DIRECTORY "${GMAN_ZBUFFERCOMPOSITE_RAYTRACER_WORKDIR}")
  set_tests_properties(zbuffercomposite_raytracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# A partly opaque polygon reads one layer at every sample well inside it, though
# its ear-clip triangles, or two Polygon requests, share an edge between facets
# of different sizes. See tests/zbufferwatertight_test.cpp.
add_executable(gman_zbufferwatertight zbufferwatertight_test.cpp)
target_link_libraries(gman_zbufferwatertight PRIVATE gman TIFF::TIFF)
add_dependencies(gman_zbufferwatertight gman_matte gman_zbuffer)

set(GMAN_ZBUFFERWATERTIGHT_ZBUFFER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/zbufferwatertight-zbuffer-run")
file(MAKE_DIRECTORY "${GMAN_ZBUFFERWATERTIGHT_ZBUFFER_WORKDIR}")

add_test(NAME zbufferwatertight_zbuffer
  COMMAND gman_zbufferwatertight $<TARGET_FILE:gman_cli>
                                 "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                                 gmanzbuffer
  WORKING_DIRECTORY "${GMAN_ZBUFFERWATERTIGHT_ZBUFFER_WORKDIR}")
set_tests_properties(zbufferwatertight_zbuffer PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# The z-buffer rasterizes its faces in batches and bands of sample rows: every batch of a 160,002-face frame is drawn,
# equal-depth faces composite in the order they are drawn, and a magnified sliver and a full-view surface read one
# layer at every sample across every band. See tests/zbufferbands_test.cpp.
add_executable(gman_zbufferbands zbufferbands_test.cpp)
target_link_libraries(gman_zbufferbands PRIVATE gman TIFF::TIFF)
add_dependencies(gman_zbufferbands gman_matte gman_zbuffer)

foreach(GMAN_ZBUFFERBANDS_FIXTURE batches cards magnified cover clipped)
  set(GMAN_ZBUFFERBANDS_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/zbufferbands-${GMAN_ZBUFFERBANDS_FIXTURE}-run")
  file(MAKE_DIRECTORY "${GMAN_ZBUFFERBANDS_WORKDIR}")

  add_test(NAME zbufferbands_${GMAN_ZBUFFERBANDS_FIXTURE}
    COMMAND gman_zbufferbands $<TARGET_FILE:gman_cli>
                              "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                              ${GMAN_ZBUFFERBANDS_FIXTURE}
    WORKING_DIRECTORY "${GMAN_ZBUFFERBANDS_WORKDIR}")
  set_tests_properties(zbufferbands_${GMAN_ZBUFFERBANDS_FIXTURE} PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endforeach()

# A normal map's light fades to zero at the smooth terminator under both renderers, and the lit face keeps its light.
add_executable(gman_bumpterminator bumpterminator_test.cpp)
target_link_libraries(gman_bumpterminator PRIVATE gman TIFF::TIFF)
add_dependencies(gman_bumpterminator gman_paintedplastic gman_matte)

if(GMAN_BUILD_RAYTRACER)
  add_dependencies(gman_bumpterminator gman_raytracer)

  set(GMAN_BUMPTERMINATOR_RAYTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/bumpterminator-raytracer-run")
  file(MAKE_DIRECTORY "${GMAN_BUMPTERMINATOR_RAYTRACER_WORKDIR}")

  add_test(NAME bumpterminator_raytracer
    COMMAND gman_bumpterminator $<TARGET_FILE:gman_cli>
                                "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                                gmanraytracer
    WORKING_DIRECTORY "${GMAN_BUMPTERMINATOR_RAYTRACER_WORKDIR}")
  set_tests_properties(bumpterminator_raytracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

if(GMAN_BUILD_PATHTRACER)
  add_dependencies(gman_bumpterminator gman_pathtracer)

  set(GMAN_BUMPTERMINATOR_PATHTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/bumpterminator-pathtracer-run")
  file(MAKE_DIRECTORY "${GMAN_BUMPTERMINATOR_PATHTRACER_WORKDIR}")

  add_test(NAME bumpterminator_pathtracer
    COMMAND gman_bumpterminator $<TARGET_FILE:gman_cli>
                                "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                                gmanpathtracer
    WORKING_DIRECTORY "${GMAN_BUMPTERMINATOR_PATHTRACER_WORKDIR}")
  set_tests_properties(bumpterminator_pathtracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# The outline of a smooth mesh is lit as the surface beside it under both tracers.
add_executable(gman_outlinelight outlinelight_test.cpp)
target_link_libraries(gman_outlinelight PRIVATE gman TIFF::TIFF)
add_dependencies(gman_outlinelight gman_matte)

if(GMAN_BUILD_RAYTRACER)
  add_dependencies(gman_outlinelight gman_raytracer)

  set(GMAN_OUTLINELIGHT_RAYTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/outlinelight-raytracer-run")
  file(MAKE_DIRECTORY "${GMAN_OUTLINELIGHT_RAYTRACER_WORKDIR}")

  add_test(NAME outlinelight_raytracer
    COMMAND gman_outlinelight $<TARGET_FILE:gman_cli>
                              "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                              gmanraytracer
    WORKING_DIRECTORY "${GMAN_OUTLINELIGHT_RAYTRACER_WORKDIR}")
  set_tests_properties(outlinelight_raytracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

if(GMAN_BUILD_PATHTRACER)
  add_dependencies(gman_outlinelight gman_pathtracer)

  set(GMAN_OUTLINELIGHT_PATHTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/outlinelight-pathtracer-run")
  file(MAKE_DIRECTORY "${GMAN_OUTLINELIGHT_PATHTRACER_WORKDIR}")

  add_test(NAME outlinelight_pathtracer
    COMMAND gman_outlinelight $<TARGET_FILE:gman_cli>
                              "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                              gmanpathtracer
    WORKING_DIRECTORY "${GMAN_OUTLINELIGHT_PATHTRACER_WORKDIR}")
  set_tests_properties(outlinelight_pathtracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# s, t (and, for a polygon, u, v) reaching texture() on quadrics, Patch and
# (General)Polygon: RiTextureCoordinates and the "s"/"t"/"st" primvars, over
# tests/rib/texcoords/*.rib -- each fixture copies tests/rib/texture.rib's
# own frame and checker.
add_executable(gman_texcoords texcoords_test.cpp)
target_link_libraries(gman_texcoords PRIVATE gman TIFF::TIFF)

set(GMAN_TEXCOORDS_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/texcoords-run")
file(MAKE_DIRECTORY "${GMAN_TEXCOORDS_WORKDIR}")

add_test(NAME texcoords
  COMMAND gman_texcoords $<TARGET_FILE:gman_cli>
                         "${CMAKE_CURRENT_SOURCE_DIR}/rib/texcoords"
  WORKING_DIRECTORY "${GMAN_TEXCOORDS_WORKDIR}")
set_tests_properties(texcoords PROPERTIES
  ENVIRONMENT "${GMAN_PHASE2_ENV}"
  LABELS integration)

# Guards buildPolygonObject's own dicing resolution against a future,
# silent coarsening: a Polygon square, diced the ordinary way, must match a
# much finer hand-diced equivalent of the identical geometry and texture
# within checkGoldenImage's own tolerance. See tests/polygondicing_test.cpp.
add_executable(gman_polygondicing polygondicing_test.cpp)
target_link_libraries(gman_polygondicing PRIVATE gman TIFF::TIFF)

set(GMAN_POLYGONDICING_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/polygondicing-run")
file(MAKE_DIRECTORY "${GMAN_POLYGONDICING_WORKDIR}")

add_test(NAME polygondicing
  COMMAND gman_polygondicing $<TARGET_FILE:gman_cli>
  WORKING_DIRECTORY "${GMAN_POLYGONDICING_WORKDIR}")
set_tests_properties(polygondicing PROPERTIES
  ENVIRONMENT "${GMAN_PHASE2_ENV}"
  LABELS integration)

# PointsPolygons and PointsGeneralPolygons: every face is the equivalent
# Polygon/GeneralPolygon, gathered through "verts" out of a shared "P".
# Direct primitive-factory calls, twin-RIB renders compared pixel by pixel
# (tests/goldenimage.h) and malformed request fixtures. See
# tests/pointspolygons_test.cpp.
add_executable(gman_pointspolygons pointspolygons_test.cpp)
target_link_libraries(gman_pointspolygons PRIVATE gman gman_raster TIFF::TIFF gman_internal_headers)

set(GMAN_POINTSPOLYGONS_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/pointspolygons-run")
file(MAKE_DIRECTORY "${GMAN_POINTSPOLYGONS_WORKDIR}")

add_test(NAME pointspolygons
  COMMAND gman_pointspolygons $<TARGET_FILE:gman_cli>
                              "${CMAKE_CURRENT_SOURCE_DIR}/rib"
  WORKING_DIRECTORY "${GMAN_POINTSPOLYGONS_WORKDIR}")
set_tests_properties(pointspolygons PROPERTIES
  ENVIRONMENT "${GMAN_PHASE2_ENV}"
  LABELS integration)

# NuPatch: GMANNuPatch implements GMANParametric with a Cox-de Boor
# evaluator, RiNuPatchV validates and sizes the request, parseNuPatch
# checks knot lengths and owns its arrays. Evaluator cases (direct
# construction), twin-RIB renders and texture-coordinates no-op fixtures
# compared pixel by pixel (tests/goldenimage.h), the ray tracer's one warning
# for a NuPatch it cannot render, and malformed/exception fixtures. See
# tests/nupatch_test.cpp.
add_executable(gman_nupatch nupatch_test.cpp)
target_link_libraries(gman_nupatch PRIVATE gman TIFF::TIFF)

set(GMAN_NUPATCH_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/nupatch-run")
file(MAKE_DIRECTORY "${GMAN_NUPATCH_WORKDIR}")

add_test(NAME nupatch
  COMMAND gman_nupatch $<TARGET_FILE:gman_cli>
                       "${CMAKE_CURRENT_SOURCE_DIR}/rib"
  WORKING_DIRECTORY "${GMAN_NUPATCH_WORKDIR}")
set_tests_properties(nupatch PROPERTIES
  ENVIRONMENT "${GMAN_PHASE2_ENV}"
  LABELS integration)

# Test-only surface shader (see its own comment): a dlopen'd module and its
# caller share nothing but computeCi's own return value, so
# environment_test.cpp's plumbing proof needs a real, loadable plugin to
# read GMANSurfaceEnv::cameraToWorld back out of a real shading call.
gman_add_plugin(gman_camerashader camerashader_test_plugin.cpp)
set_target_properties(gman_camerashader PROPERTIES OUTPUT_NAME "camerashader")

# Test-only volume shader (see its own comment): the shader
# unknownsurface_test.cpp's "loaded, but not a surface" fixture names, and
# shadermodulenames_test.cpp's Atmosphere/Interior/Exterior success check
# loads, so each type-check branch has a plugin to reach it with.
gman_add_plugin(gman_notasurface notasurface_test_plugin.cpp)
set_target_properties(gman_notasurface PROPERTIES OUTPUT_NAME "notasurface")

# Test-only surface shader (see its own comment): counts its own live
# instances, read back through its own exported GMANCountingShaderLiveCount,
# so shaderinstance_test.cpp can prove GMANLoadableShader's ownership from
# outside; shaderbsdf_test.cpp also loads it, as the plugin without a bsdf
# override its own loaded-default case needs.
gman_add_plugin(gman_countingshader countingshader_test_plugin.cpp)
set_target_properties(gman_countingshader PROPERTIES OUTPUT_NAME "countingshader")

# Test-only surface shader (see its own comment): defines GMANLoadShader but
# not GMANDestroyShader, standing in for a plugin lacking the destroy entry
# point.
gman_add_plugin(gman_nodestroyshader nodestroyshader_test_plugin.cpp)
set_target_properties(gman_nodestroyshader PROPERTIES OUTPUT_NAME "nodestroyshader")

# Test-only indirect-light pass (see its comment): answers black until
# prepare() has seen a primitive, kConstantIndirect after, and counts its
# live instances through its exported GMANConstantIndirectLiveCount.
gman_add_plugin(gman_constantindirect constantindirect_test_plugin.cpp)
target_link_libraries(gman_constantindirect PRIVATE gman_ray)
set_target_properties(gman_constantindirect PROPERTIES OUTPUT_NAME "constantindirect")

# Test-only indirect-light pass whose GMANCreateIndirectPass always
# returns null, pinning loadIndirectPass's warning on that failure.
gman_add_plugin(gman_nullindirect nullindirect_test_plugin.cpp)
target_link_libraries(gman_nullindirect PRIVATE gman_ray)
set_target_properties(gman_nullindirect PROPERTIES OUTPUT_NAME "nullindirect")

# One shader instance per Surface call: distinct instances, interleaved
# shading with no cross-talk, correct lifetime and destruction, and a
# plugin missing GMANDestroyShader refused. See tests/shaderinstance_test.cpp.
add_executable(gman_shaderinstance shaderinstance_test.cpp)
target_link_libraries(gman_shaderinstance PRIVATE gman gman_internal_headers)
add_dependencies(gman_shaderinstance gman_matte gman_plastic gman_metal gman_paintedplastic gman_shinymetal
  gman_mirror gman_glass gman_countingshader gman_nodestroyshader)

add_test(NAME shaderinstance COMMAND gman_shaderinstance)
set_tests_properties(shaderinstance PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# Test-only displacement shader (see its own comment): a correctly typed,
# real, loadable displacement plugin, so shadermodulenames_test.cpp's
# Displacement success check has a plugin to load.
gman_add_plugin(gman_identitydisplacement identitydisplacement_test_plugin.cpp)
set_target_properties(gman_identitydisplacement PROPERTIES OUTPUT_NAME "identitydisplacement")

# Test-only imager shader (see its own comment): counts its own live
# instances, read back through its own exported GMANCountingImagerLiveCount,
# so imagerownership_test.cpp and shadermodulenames_test.cpp can prove
# GMANOptions::imagerModule's ownership from outside.
gman_add_plugin(gman_countingimager countingimager_test_plugin.cpp)
set_target_properties(gman_countingimager PROPERTIES OUTPUT_NAME "countingimager")

# Test-only volume shader (see its own comment): counts its own live
# instances, read back through its own exported GMANCountingVolumeLiveCount,
# so shadermodulenames_test.cpp can prove a failed setAtmosphere releases
# the module it replaces.
gman_add_plugin(gman_countingvolume countingvolume_test_plugin.cpp)
set_target_properties(gman_countingvolume PROPERTIES OUTPUT_NAME "countingvolume")

# Every shader kind resolves its token to lib<name>.so and falls back to a
# clean, unset state on failure. See tests/shadermodulenames_test.cpp.
add_executable(gman_shadermodulenames shadermodulenames_test.cpp)
target_link_libraries(gman_shadermodulenames PRIVATE gman gman_internal_headers)
add_dependencies(gman_shadermodulenames gman_zbuffer gman_matte gman_notasurface gman_nodestroyshader
  gman_identitydisplacement gman_plastic gman_countingimager gman_countingvolume)

add_test(NAME shadermodulenames COMMAND gman_shadermodulenames)
set_tests_properties(shadermodulenames PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# Test-only displacement shader whose parameters pick the one
# GMANDisplacementEnv builtin an instance calls. See
# tests/displaceprobe_test_plugin.cpp.
gman_add_plugin(gman_displaceprobe displaceprobe_test_plugin.cpp)
set_target_properties(gman_displaceprobe PROPERTIES OUTPUT_NAME "displaceprobe")

# A displacement shader reads a texture, noise and every space through its env
# and answers a point and an optional normal, and RiDisplacement records the
# transformation that is its "shader" space. Driven through a
# GMANRenderManImpl. Runs in a directory of its own. See
# tests/displaceshader_test.cpp.
add_executable(gman_displaceshader displaceshader_test.cpp)
target_link_libraries(gman_displaceshader PRIVATE gman gman_internal_headers TIFF::TIFF)
add_dependencies(gman_displaceshader gman_displaceprobe gman_matte)

set(GMAN_DISPLACESHADER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/displaceshader-run")
file(MAKE_DIRECTORY "${GMAN_DISPLACESHADER_WORKDIR}")

add_test(NAME displaceshader
  COMMAND gman_displaceshader
  WORKING_DIRECTORY "${GMAN_DISPLACESHADER_WORKDIR}")
set_tests_properties(displaceshader PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# GMANOptions::imagerModule frees exactly one instance per owner, driven
# through the real C API with a nested RiFrameBegin/RiImagerV/RiFrameEnd, so
# an instance lives until its last owning frame releases it. See
# tests/imagerownership_test.cpp.
add_executable(gman_imagerownership imagerownership_test.cpp)
target_link_libraries(gman_imagerownership PRIVATE gman gman_internal_headers)
add_dependencies(gman_imagerownership gman_countingimager gman_zbuffer)

add_test(NAME imagerownership COMMAND gman_imagerownership)
set_tests_properties(imagerownership PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# Imager "background" places its colour behind each pixel's uncovered part under
# every renderer, after exposure and before quantization, and writes alpha 1.
# See imagerbackground_test.cpp's own comment. Each renderer writes the same
# TIFF names, so each gets its own WORKING_DIRECTORY.
add_executable(gman_imagerbackground imagerbackground_test.cpp)
target_link_libraries(gman_imagerbackground PRIVATE gman TIFF::TIFF)
add_dependencies(gman_imagerbackground gman_background gman_matte gman_zbuffer)

set(GMAN_IMAGERBACKGROUND_ZBUFFER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/imagerbackground-zbuffer-run")
file(MAKE_DIRECTORY "${GMAN_IMAGERBACKGROUND_ZBUFFER_WORKDIR}")

add_test(NAME imagerbackground_zbuffer
  COMMAND gman_imagerbackground $<TARGET_FILE:gman_cli>
                                "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                                gmanzbuffer
  WORKING_DIRECTORY "${GMAN_IMAGERBACKGROUND_ZBUFFER_WORKDIR}")
set_tests_properties(imagerbackground_zbuffer PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

if(GMAN_BUILD_RAYTRACER)
  add_dependencies(gman_imagerbackground gman_raytracer)

  set(GMAN_IMAGERBACKGROUND_RAYTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/imagerbackground-raytracer-run")
  file(MAKE_DIRECTORY "${GMAN_IMAGERBACKGROUND_RAYTRACER_WORKDIR}")

  add_test(NAME imagerbackground_raytracer
    COMMAND gman_imagerbackground $<TARGET_FILE:gman_cli>
                                  "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                                  gmanraytracer
    WORKING_DIRECTORY "${GMAN_IMAGERBACKGROUND_RAYTRACER_WORKDIR}")
  set_tests_properties(imagerbackground_raytracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

if(GMAN_BUILD_PATHTRACER)
  add_dependencies(gman_imagerbackground gman_pathtracer)

  set(GMAN_IMAGERBACKGROUND_PATHTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/imagerbackground-pathtracer-run")
  file(MAKE_DIRECTORY "${GMAN_IMAGERBACKGROUND_PATHTRACER_WORKDIR}")

  add_test(NAME imagerbackground_pathtracer
    COMMAND gman_imagerbackground $<TARGET_FILE:gman_cli>
                                  "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                                  gmanpathtracer
    WORKING_DIRECTORY "${GMAN_IMAGERBACKGROUND_PATHTRACER_WORKDIR}")
  set_tests_properties(imagerbackground_pathtracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# GMANSurfaceEnv::ambient() ignores indirect and indirectDiffuse() returns
# it, directly and through gman::shade against matte, plastic and
# paintedplastic appearances loaded the same factory way, where Kd alone
# gates the bounce. See tests/indirectambient_test.cpp.
add_executable(gman_indirectambient indirectambient_test.cpp)
target_link_libraries(gman_indirectambient PRIVATE gman)
add_dependencies(gman_indirectambient gman_matte gman_plastic gman_paintedplastic)

add_test(NAME indirectambient COMMAND gman_indirectambient)
set_tests_properties(indirectambient PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# gman::hitSurfacePoint's field mapping off a real BVH hit, and
# gman::albedo's parity with gman::shade's Ci at the same point for a
# sphere and a polygon carrying "st". A null shader answers Cs clamped to
# [0, 1]. See tests/albedoenv_test.cpp.
add_executable(gman_albedoenv albedoenv_test.cpp)
target_link_libraries(gman_albedoenv PRIVATE gman gman_ray)

add_test(NAME albedoenv COMMAND gman_albedoenv)
set_tests_properties(albedoenv PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# The shading-language spline family in include/gmanslapi.h and
# GMANSurfaceEnv::spline's basis dispatch: each basis evaluates its own curve,
# reads only its control values at and beyond the ends of [0, 1], and an
# unknown basis name throws, and a NaN value evaluates as value 0. See
# tests/slspline_test.cpp.
add_executable(gman_slspline slspline_test.cpp)
target_link_libraries(gman_slspline PRIVATE gman)

add_test(NAME slspline COMMAND gman_slspline)
set_tests_properties(slspline PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# RiOptionV's handling of Option "radiosity" "float elementsize":
# unset reads 0, a later Option replaces an earlier one, a non-finite or
# non-positive value leaves it unchanged, and an unrelated Option --
# "render" "string indirect" included -- changes nothing. See
# tests/radiosityoption_test.cpp.
add_executable(gman_radiosityoption radiosityoption_test.cpp)
target_link_libraries(gman_radiosityoption PRIVATE gman gman_internal_headers)

add_test(NAME radiosityoption COMMAND gman_radiosityoption)
set_tests_properties(radiosityoption PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# gman::loadIndirectPass: a real module answers through its entry
# points, a missing or wrong module answers null, a module whose create
# function itself returns null warns and answers null too, and the
# deleter frees through the module rather than through a plain delete.
# See tests/indirectpass_test.cpp.
add_executable(gman_indirectpass indirectpass_test.cpp)
target_link_libraries(gman_indirectpass PRIVATE gman gman_ray gman_internal_headers)
add_dependencies(gman_indirectpass gman_constantindirect gman_nullindirect gman_matte)

add_test(NAME indirectpass COMMAND gman_indirectpass)
set_tests_properties(indirectpass PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# environment(), MakeLatLongEnvironment and shinymetal (RISpec 3.2 Sec
# 7.1.2, Sec 15.7.2, Appendix A.2.4): camera-to-world reaching the shading
# path, the writer and lookup, and shinymetal rendered under three camera
# orientations. See tests/environment_test.cpp.
add_executable(gman_environment environment_test.cpp)
target_link_libraries(gman_environment PRIVATE gman gman_raster TIFF::TIFF gman_internal_headers)
add_dependencies(gman_environment gman_camerashader gman_shinymetal)

set(GMAN_ENVIRONMENT_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/environment-run")
file(MAKE_DIRECTORY "${GMAN_ENVIRONMENT_WORKDIR}")

add_test(NAME environment
  COMMAND gman_environment $<TARGET_FILE:gman_cli>
                           "${CMAKE_CURRENT_SOURCE_DIR}/rib"
  WORKING_DIRECTORY "${GMAN_ENVIRONMENT_WORKDIR}")
set_tests_properties(environment PROPERTIES
  ENVIRONMENT "${GMAN_PHASE2_ENV}"
  LABELS integration)

# gmanlog's sink: setLogFile releases logMutex before it logs its own
# line, so it does not deadlock. Also proves one trailing newline, a
# suppressed level skipping formatting, and eight concurrent writers landing
# 8000 whole lines.
add_executable(gman_log log_test.cpp)
target_link_libraries(gman_log PRIVATE gman)

set(GMAN_LOG_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/log-run")
file(MAKE_DIRECTORY "${GMAN_LOG_WORKDIR}")

add_test(NAME log
  COMMAND gman_log
  WORKING_DIRECTORY "${GMAN_LOG_WORKDIR}")
set_tests_properties(log PROPERTIES
  LABELS integration)

# The library starts at LOGLVL_WARNING; verbose() shows at LOGLVL_VERBOSE and LOGLVL_DEBUG alone.
# See tests/logverbose_test.cpp.
add_executable(gman_logverbose logverbose_test.cpp)
target_link_libraries(gman_logverbose PRIVATE gman)

set(GMAN_LOGVERBOSE_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/logverbose-run")
file(MAKE_DIRECTORY "${GMAN_LOGVERBOSE_WORKDIR}")

add_test(NAME logverbose
  COMMAND gman_logverbose
  WORKING_DIRECTORY "${GMAN_LOGVERBOSE_WORKDIR}")
set_tests_properties(logverbose PROPERTIES
  LABELS integration)

# gman::parallelFor's contract: exactly once per index, the serial path at
# workers=1, worker indices and thread ownership, actual parallelism, and
# an exception from one body stopping every worker before reaching the
# calling thread.
add_executable(gman_parallel parallel_test.cpp)
target_link_libraries(gman_parallel PRIVATE gman gman_internal_headers)

add_test(NAME parallel COMMAND gman_parallel)
set_tests_properties(parallel PROPERTIES
  LABELS unit)

# The progress line: the formatter, its durations and the option that asks for it.
# See tests/renderprogressformat_test.cpp.
add_executable(gman_renderprogressformat renderprogressformat_test.cpp)
target_link_libraries(gman_renderprogressformat PRIVATE gman)

add_test(NAME renderprogressformat COMMAND gman_renderprogressformat)
set_tests_properties(renderprogressformat PROPERTIES
  LABELS unit)

# At the debug level RowProgress logs one line per whole percent, however many rows
# finish between two, and gman::ProgressPace logs the lines due by the times it is
# given. See tests/renderprogressrows_test.cpp.
add_executable(gman_renderprogressrows renderprogressrows_test.cpp)
target_link_libraries(gman_renderprogressrows PRIVATE gman gman_internal_headers)

add_test(NAME renderprogressrows COMMAND gman_renderprogressrows)
set_tests_properties(renderprogressrows PROPERTIES
  LABELS integration)

# Option "statistics" "integer progress" [1] makes the ray and path tracers log, at
# the debug level, one line per whole percent of rows, ending at 100%, and leaves
# the image unchanged; --progress does the same for a RIB that sets no option, under
# the z-buffer too, which counts surfaces. The lines, the radiosity solve's too,
# print on stderr, and a quick render prints none below the debug level. See
# tests/renderprogress_test.cpp.
if(GMAN_BUILD_RAYTRACER AND GMAN_BUILD_PATHTRACER)
  add_executable(gman_renderprogress renderprogress_test.cpp)
  add_dependencies(gman_renderprogress gman_zbuffer gman_raytracer gman_pathtracer gman_matte)
  set(GMAN_RENDERPROGRESS_PASSES)
  if(GMAN_BUILD_RADIOSITY)
    add_dependencies(gman_renderprogress gman_radiosity)
    set(GMAN_RENDERPROGRESS_PASSES radiosity)
  endif()

  set(GMAN_RENDERPROGRESS_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/renderprogress-run")
  file(MAKE_DIRECTORY "${GMAN_RENDERPROGRESS_WORKDIR}")

  add_test(NAME renderprogress
    COMMAND gman_renderprogress $<TARGET_FILE:gman_cli>
                                "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                                gmanraytracer gmanpathtracer gmanzbuffer ${GMAN_RENDERPROGRESS_PASSES}
    WORKING_DIRECTORY "${GMAN_RENDERPROGRESS_WORKDIR}")
  set_tests_properties(renderprogress PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# A render without a warning prints nothing by default and under -v one line naming the image
# and the renderer. Under -vv it logs the primitive count of the world, the settings held by
# core, the renderer, for the ray tracer whether radiosity is on, and the sampling options that
# only the renderer uses. See tests/renderlog_test.cpp.
add_executable(gman_renderlog renderlog_test.cpp)
add_dependencies(gman_renderlog gman_zbuffer gman_matte)
set(GMAN_RENDERLOG_RENDERERS gmanzbuffer)
if(GMAN_BUILD_RAYTRACER)
  add_dependencies(gman_renderlog gman_raytracer)
  list(APPEND GMAN_RENDERLOG_RENDERERS gmanraytracer)
endif()
if(GMAN_BUILD_PATHTRACER)
  add_dependencies(gman_renderlog gman_pathtracer)
  list(APPEND GMAN_RENDERLOG_RENDERERS gmanpathtracer)
endif()

if(GMAN_BUILD_RAYTRACER AND GMAN_BUILD_RADIOSITY)
  add_dependencies(gman_renderlog gman_radiosity)
  list(APPEND GMAN_RENDERLOG_RENDERERS radiosity)
endif()

set(GMAN_RENDERLOG_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/renderlog-run")
file(MAKE_DIRECTORY "${GMAN_RENDERLOG_WORKDIR}")

add_test(NAME renderlog
  COMMAND gman_renderlog $<TARGET_FILE:gman_cli> ${GMAN_RENDERLOG_RENDERERS}
  WORKING_DIRECTORY "${GMAN_RENDERLOG_WORKDIR}")
set_tests_properties(renderlog PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# Library layering: every include in the production tree points down a layer,
# a private header stays in its library, and a file names only its library's
# export macro. See tests/librarylayering_test.cpp for the table.
add_executable(gman_librarylayering librarylayering_test.cpp)
add_test(NAME librarylayering
  COMMAND gman_librarylayering "${CMAKE_SOURCE_DIR}" ${GMAN_SOURCE_PATHS})
set_tests_properties(librarylayering PROPERTIES
  LABELS integration)

# gman::gammaCorrected: identity at gain 1/gamma 1 (no golden image moves), the
# pow(gain * channel, 1/gamma) shape, and the sub-byte precision case.
add_executable(gman_gamma gamma_test.cpp)
target_link_libraries(gman_gamma PRIVATE gman)

add_test(NAME gamma COMMAND gman_gamma)
set_tests_properties(gamma PROPERTIES
  LABELS unit)

# GMANSurfaceEnv's occlusion hook -- diffuse()/specular() scale each
# non-ambient light by occluder->transmission(), ambient() ignores
# it, and a point/distant light reports the distance and
# direction the contract promises.
add_executable(gman_occlusion occlusion_test.cpp)
target_link_libraries(gman_occlusion PRIVATE gman)

add_test(NAME occlusion COMMAND gman_occlusion)
set_tests_properties(occlusion PROPERTIES
  LABELS unit)

# GMANSurfaceEnv::specular() sums only the lights on n's side, n.L > 0: a light behind n
# adds no highlight and a light in front adds the highlight it always did.
add_executable(gman_specularhemisphere specularhemisphere_test.cpp)
target_link_libraries(gman_specularhemisphere PRIVATE gman)

add_test(NAME specularhemisphere COMMAND gman_specularhemisphere)
set_tests_properties(specularhemisphere PROPERTIES
  LABELS unit)

# The tracer hook -- a null tracer degrades trace() to black, a bound
# one sees this env's own P/Ng and the caller's R, and gman::shade
# forwards its own tracer argument to the shader it runs.
add_executable(gman_trace trace_test.cpp)
target_link_libraries(gman_trace PRIVATE gman)

add_test(NAME trace COMMAND gman_trace)
set_tests_properties(trace PROPERTIES
  LABELS unit)

# GMANReflect, GMANRefract and GMANFresnel at known angles, through
# GMANSurfaceEnv's own wrapper and, for the six-argument overload, the
# free function directly.
add_executable(gman_reflectrefract reflectrefract_test.cpp)
target_link_libraries(gman_reflectrefract PRIVATE gman)

add_test(NAME reflectrefract COMMAND gman_reflectrefract)
set_tests_properties(reflectrefract PROPERTIES
  LABELS unit)

# gman::dielectricFresnel at normal and grazing incidence, past the critical angle, across a sweep against
# Fresnel's sine and tangent form, under reciprocity, at an index-matched interface and for the sign
# and NaN of its cosine, and GMANFresnel's agreement with it. See dielectricfresnel_test.cpp.
add_executable(gman_dielectricfresnel dielectricfresnel_test.cpp)
target_link_libraries(gman_dielectricfresnel PRIVATE gman)

add_test(NAME dielectricfresnel COMMAND gman_dielectricfresnel)
set_tests_properties(dielectricfresnel PROPERTIES
  LABELS unit)

# Mirror and glass, loaded exactly as defaultSurfaceShader() loads
# matte -- libmirror.so/libglass.so built first, found by bare name at
# runtime through LD_LIBRARY_PATH/DYLD_LIBRARY_PATH.
add_executable(gman_mirrorglass mirrorglass_test.cpp)
target_link_libraries(gman_mirrorglass PRIVATE gman)
add_dependencies(gman_mirrorglass gman_mirror gman_glass gman_shinymetal)

add_test(NAME mirrorglass COMMAND gman_mirrorglass)
set_tests_properties(mirrorglass PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# The diffuse-albedo query: the base default and each built-in shader's own
# answer, loaded the same way mirrorglass_test.cpp loads mirror and glass.
# Its own working directory, since the paintedplastic case writes and reads
# a texture file relative to cwd.
add_executable(gman_shaderalbedo shaderalbedo_test.cpp)
target_link_libraries(gman_shaderalbedo PRIVATE gman TIFF::TIFF)
add_dependencies(gman_shaderalbedo gman_matte gman_plastic gman_paintedplastic gman_metal gman_shinymetal gman_mirror
  gman_glass)

set(GMAN_SHADERALBEDO_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/shaderalbedo-run")
file(MAKE_DIRECTORY "${GMAN_SHADERALBEDO_WORKDIR}")

add_test(NAME shaderalbedo COMMAND gman_shaderalbedo
  WORKING_DIRECTORY "${GMAN_SHADERALBEDO_WORKDIR}")
set_tests_properties(shaderalbedo PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# paintedplastic's "normalname" bends its shading normal in computeCi and bsdf.
add_executable(gman_normalmap normalmap_test.cpp)
target_link_libraries(gman_normalmap PRIVATE gman TIFF::TIFF)
add_dependencies(gman_normalmap gman_paintedplastic)

set(GMAN_NORMALMAP_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/normalmap-run")
file(MAKE_DIRECTORY "${GMAN_NORMALMAP_WORKDIR}")

add_test(NAME normalmap COMMAND gman_normalmap
  WORKING_DIRECTORY "${GMAN_NORMALMAP_WORKDIR}")
set_tests_properties(normalmap PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# Ray tracer core, unit 1: GMANViewingSystem answers a camera-space ray
# (cameraRay) as well as a world-space one (ray), and pins the [tmin,
# tmax] interval every GMANRay defaults to.
add_executable(gman_cameraray cameraray_test.cpp)
target_link_libraries(gman_cameraray PRIVATE gman gman_internal_headers)

add_test(NAME cameraray COMMAND gman_cameraray)
set_tests_properties(cameraray PROPERTIES
  LABELS unit)

# solveRayQuadratic, the double a*t^2+b*t+c == 0 solver the
# sphere and the four swept quadrics' intersectors share, its linear
# branch exact and its quadratic branch stable under cancellation.
add_executable(gman_rayquadratic rayquadratic_test.cpp)
target_link_libraries(gman_rayquadratic PRIVATE gman gman_ray gman_ray_internal_headers)

add_test(NAME rayquadratic COMMAND gman_rayquadratic)
set_tests_properties(rayquadratic PROPERTIES
  LABELS unit)

# gman::solveQuartic against quartics built from known
# dyadic roots. The compiled solver lives in gman_ray; gmanrayquartic.h
# is a libgmanray/ header, reached through gman_ray_internal_headers.
add_executable(gman_rayquartic rayquartic_test.cpp)
target_link_libraries(gman_rayquartic PRIVATE gman gman_ray gman_ray_internal_headers)

add_test(NAME rayquartic COMMAND gman_rayquartic)
set_tests_properties(rayquartic PROPERTIES
  LABELS unit)

# gman::offsetDistance, the ray-origin displacement gmanrayoffset.h defines:
# zero at zero, linear in the magnitude and at least 8 ulps of it at every
# normal magnitude, on both sides of zero.
add_executable(gman_rayoffset rayoffset_test.cpp)
target_link_libraries(gman_rayoffset PRIVATE gman gman_internal_headers)

add_test(NAME rayoffset COMMAND gman_rayoffset)
set_tests_properties(rayoffset PROPERTIES
  LABELS unit)

# Ray tracer core, unit 2: GMANRaySphere::intersect, linked against
# gman_ray, where ray geometry lives unconditionally, so this still
# builds and runs with GMAN_BUILD_RAYTRACER off.
add_executable(gman_raysphere raysphere_test.cpp)
target_link_libraries(gman_raysphere PRIVATE gman gman_ray)

add_test(NAME raysphere COMMAND gman_raysphere)
set_tests_properties(raysphere PROPERTIES
  LABELS unit)

# Every quadric intersector's hit sits on its implicit surface
# and its own ray at origin distances 5, 1e4 and 1e6, linked against
# gman_ray for the same reason as gman_raysphere above.
add_executable(gman_rayhitprecision rayhitprecision_test.cpp)
target_link_libraries(gman_rayhitprecision PRIVATE gman gman_ray)

add_test(NAME rayhitprecision COMMAND gman_rayhitprecision)
set_tests_properties(rayhitprecision PROPERTIES
  LABELS unit)

# GMANRayDisk::intersect, linked against gman_ray for the
# same reason as gman_raysphere above.
add_executable(gman_raydisk raydisk_test.cpp)
target_link_libraries(gman_raydisk PRIVATE gman gman_ray)

add_test(NAME raydisk COMMAND gman_raydisk)
set_tests_properties(raydisk PROPERTIES
  LABELS unit)

# GMANRayPolygon::intersect, linked against gman_ray for
# the same reason as gman_raysphere above.
add_executable(gman_raypolygon raypolygon_test.cpp)
target_link_libraries(gman_raypolygon PRIVATE gman gman_ray)

add_test(NAME raypolygon COMMAND gman_raypolygon)
set_tests_properties(raypolygon PROPERTIES
  LABELS unit)

# GMANRayCylinder::intersect, linked against gman_ray for
# the same reason as gman_raysphere above.
add_executable(gman_raycylinder raycylinder_test.cpp)
target_link_libraries(gman_raycylinder PRIVATE gman gman_ray)

add_test(NAME raycylinder COMMAND gman_raycylinder)
set_tests_properties(raycylinder PROPERTIES
  LABELS unit)

# GMANRayCone::intersect, linked against gman_ray for the
# same reason as gman_raysphere above.
add_executable(gman_raycone raycone_test.cpp)
target_link_libraries(gman_raycone PRIVATE gman gman_ray)

add_test(NAME raycone COMMAND gman_raycone)
set_tests_properties(raycone PROPERTIES
  LABELS unit)

# GMANRayParaboloid::intersect, linked against gman_ray
# for the same reason as gman_raysphere above.
add_executable(gman_rayparaboloid rayparaboloid_test.cpp)
target_link_libraries(gman_rayparaboloid PRIVATE gman gman_ray)

add_test(NAME rayparaboloid COMMAND gman_rayparaboloid)
set_tests_properties(rayparaboloid PROPERTIES
  LABELS unit)

# GMANRayHyperboloid::intersect, linked against gman_ray
# for the same reason as gman_raysphere above.
add_executable(gman_rayhyperboloid rayhyperboloid_test.cpp)
target_link_libraries(gman_rayhyperboloid PRIVATE gman gman_ray)

add_test(NAME rayhyperboloid COMMAND gman_rayhyperboloid)
set_tests_properties(rayhyperboloid PROPERTIES
  LABELS unit)

# The flat-annulus hyperboloid (point1.z == point2.z): z carries no
# information about v on this plane, so v comes from the plane hit's own
# radius, and the wedge is a spiral sector since phi(v) varies with v.
add_executable(gman_hyperboloidflatannulus hyperboloidflatannulus_test.cpp)
target_link_libraries(gman_hyperboloidflatannulus PRIVATE gman gman_ray)

add_test(NAME hyperboloidflatannulus COMMAND gman_hyperboloidflatannulus)
set_tests_properties(hyperboloidflatannulus PROPERTIES
  LABELS unit)

# GMANHyperboloid::getNormal where the segment ends on the z axis: the
# hyperboloid that sweeps Cone 1 1 360 matches the cone's normal, apex
# included.
add_executable(gman_hyperboloidaxisnormal hyperboloidaxisnormal_test.cpp)
target_link_libraries(gman_hyperboloidaxisnormal PRIVATE gman)

add_test(NAME hyperboloidaxisnormal COMMAND gman_hyperboloidaxisnormal)
set_tests_properties(hyperboloidaxisnormal PROPERTIES
  LABELS unit)

# GMANRayTorus::intersect, linked against
# gman_ray for the same reason as gman_raysphere above.
add_executable(gman_raytorus raytorus_test.cpp)
target_link_libraries(gman_raytorus PRIVATE gman gman_ray)

add_test(NAME raytorus COMMAND gman_raytorus)
set_tests_properties(raytorus PROPERTIES
  LABELS unit)

# Every ray primitive's camera-space bbox -- containment, tightness,
# the singular guard and the degenerate, non-singular case -- linked
# against gman_ray for the same reason as gman_raysphere above. See
# tests/raybbox_test.cpp.
add_executable(gman_raybbox raybbox_test.cpp)
target_link_libraries(gman_raybbox PRIVATE gman gman_ray)

add_test(NAME raybbox COMMAND gman_raybbox)
set_tests_properties(raybbox PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# The seven quadrics' getObjectToCamera() and GMANRayPolygon's
# getOuterLoop()/getPlaneNormal()/isDegenerate(): each returns exactly what
# its primitive was built with, linked against gman_ray -- every
# header these accessors need is public. See
# tests/rayplacementaccessors_test.cpp.
add_executable(gman_rayplacementaccessors rayplacementaccessors_test.cpp)
target_link_libraries(gman_rayplacementaccessors PRIVATE gman gman_ray)

add_test(NAME rayplacementaccessors COMMAND gman_rayplacementaccessors)
set_tests_properties(rayplacementaccessors PROPERTIES
  LABELS unit)

# GMANRayBVH, tested standalone against a hand-built
# GMANWorld -- identical hits against a linear scan and a
# bounded primitive-test count -- linked against gman_ray for the same
# reason as gman_raysphere above. See tests/raybvh_test.cpp.
add_executable(gman_raybvh raybvh_test.cpp)
target_link_libraries(gman_raybvh PRIVATE gman gman_ray)

add_test(NAME raybvh COMMAND gman_raybvh)
set_tests_properties(raybvh PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# No NaN enters, crosses or leaves the ray kernel: untraceable rays, a
# denormal direction component and a NaN box through GMANRayBVH. See
# tests/raykernelnan_test.cpp.
add_executable(gman_raykernelnan raykernelnan_test.cpp)
target_link_libraries(gman_raykernelnan PRIVATE gman gman_ray)

add_test(NAME raykernelnan COMMAND gman_raykernelnan)
set_tests_properties(raykernelnan PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# GMANHit's dPdu and dPdv for every ray primitive, by finite differences on
# the intersector's own hits, and through gman::shade to a shader. See
# tests/raysurfacederivatives_test.cpp.
add_executable(gman_raysurfacederivatives raysurfacederivatives_test.cpp)
target_link_libraries(gman_raysurfacederivatives PRIVATE gman gman_ray)

add_test(NAME raysurfacederivatives COMMAND gman_raysurfacederivatives)
set_tests_properties(raysurfacederivatives PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# Proves GMANRayBVH::nearestHit and GMANRayOccluder::transmission
# re-entrant: a probe primitive nests a second call, on the same tree, mid-
# traversal, and both the nested and the outer result must match their own
# standalone calls. Linked against gman_ray, where both live --
# the proof that the geometry, the BVH and the occluder are gman_ray's, not
# the plugin's.
add_executable(gman_raybvhreentrant raybvhreentrant_test.cpp)
target_link_libraries(gman_raybvhreentrant PRIVATE gman gman_ray)

add_test(NAME raybvhreentrant COMMAND gman_raybvhreentrant)
set_tests_properties(raybvhreentrant PROPERTIES
  LABELS unit)

# GMANRayBVH::nearestHit's own traversal, and GMANRayOccluder::transmission's
# walk across it, make no heap allocation -- a global operator new/delete
# override counts allocations across a batch of calls. The override lives in
# raybvhallocator.cpp, its own translation unit, so a compiler inlining a
# call site back to malloc/free sees only one half of a pairing in each
# file. See tests/raybvhalloc_test.cpp.
add_executable(gman_raybvhalloc raybvhalloc_test.cpp raybvhallocator.cpp)
target_link_libraries(gman_raybvhalloc PRIVATE gman gman_ray)

add_test(NAME raybvhalloc COMMAND gman_raybvhalloc)
set_tests_properties(raybvhalloc PROPERTIES
  LABELS unit)

# GMANRayPrimitiveFactory::getRSPolygonMesh builds a multi-loop GMANRayPolygon
# for a GeneralPolygon face -- a hole misses at its centre, the ring
# between hole and edge hits, and a point outside the outer loop misses --
# and a Polygon's one-loop case keeps the same hits on the same three rays.
# See tests/raypolygonhole_test.cpp.
add_executable(gman_raypolygonhole raypolygonhole_test.cpp)
target_link_libraries(gman_raypolygonhole PRIVATE gman gman_ray gman_internal_headers)

add_test(NAME raypolygonhole COMMAND gman_raypolygonhole)
set_tests_properties(raypolygonhole PROPERTIES
  LABELS integration)

# A ray through the boundary of a polygon's outer ring hits it, so a ceiling
# and two walls meeting at shared edges leave no gap, on any side of the
# ring's projected axes; a ray 1e-5 or 1e-3 past an edge misses. See
# tests/raypolygonseam_test.cpp.
add_executable(gman_raypolygonseam raypolygonseam_test.cpp)
target_link_libraries(gman_raypolygonseam PRIVATE gman gman_ray)

add_test(NAME raypolygonseam COMMAND gman_raypolygonseam)
set_tests_properties(raypolygonseam PROPERTIES
  LABELS unit)

# A shared edge is one exact computation: a ray near it hits exactly one of its two faces. See tests/raypolygonwatertight_test.cpp.
add_executable(gman_raypolygonwatertight raypolygonwatertight_test.cpp)
target_link_libraries(gman_raypolygonwatertight PRIVATE gman gman_ray)

add_test(NAME raypolygonwatertight COMMAND gman_raypolygonwatertight)
set_tests_properties(raypolygonwatertight PROPERTIES
  LABELS unit)

# No light leaks through the edge where two walls meet. See
# tests/walledge_test.cpp.
add_executable(gman_walledge walledge_test.cpp)
target_link_libraries(gman_walledge PRIVATE gman gman_ray)

add_test(NAME walledge COMMAND gman_walledge)
set_tests_properties(walledge PROPERTIES
  LABELS unit)

# A polygon face's hit is the same at every scale of its scene. See
# tests/raypolygonscale_test.cpp.
add_executable(gman_raypolygonscale raypolygonscale_test.cpp)
target_link_libraries(gman_raypolygonscale PRIVATE gman gman_ray)

add_test(NAME raypolygonscale COMMAND gman_raypolygonscale)
set_tests_properties(raypolygonscale PROPERTIES
  LABELS unit)

# A degenerate Polygon (collinear points) yields no primitive: the factory
# returns an empty owner. See tests/raypolygondegenerate_test.cpp.
add_executable(gman_raypolygondegenerate raypolygondegenerate_test.cpp)
target_link_libraries(gman_raypolygondegenerate PRIVATE gman gman_ray gman_internal_headers)

add_test(NAME raypolygondegenerate COMMAND gman_raypolygondegenerate)
set_tests_properties(raypolygondegenerate PROPERTIES
  LABELS integration)

# GMANRayPrimitiveFactory::getRSPolygonMesh returns one internal mesh
# primitive for a PointsPolygons request; GMANRayBVH::build flattens it
# into one entry per face. A ray aimed at a face reports the face's own
# polygon, not the mesh, as hitPrimitive, and a fan of rays across a cube
# agrees, face by face, between the BVH, the mesh's own linear intersect
# and the analytic nearest face. See tests/polygonmeshbvh_test.cpp.
add_executable(gman_polygonmeshbvh polygonmeshbvh_test.cpp)
target_link_libraries(gman_polygonmeshbvh PRIVATE gman gman_ray gman_internal_headers)

add_test(NAME polygonmeshbvh COMMAND gman_polygonmeshbvh)
set_tests_properties(polygonmeshbvh PROPERTIES
  LABELS integration)

# A PointsPolygons face's own "s"/"t" is gathered through "verts" out of
# the shared "P" pool, not indexed by local slot --
# tests/rib/pointspolygons_textured.rib's own two faces, cast at each
# one's off-centre local (0.25, 0.3), where a constant, swapped or
# mirrored (s, t) would still fail even though both faces' centroids alone
# could not tell it apart. See tests/polygonmeshtexcoord_test.cpp.
add_executable(gman_polygonmeshtexcoord polygonmeshtexcoord_test.cpp)
target_link_libraries(gman_polygonmeshtexcoord PRIVATE gman gman_ray gman_internal_headers)

add_test(NAME polygonmeshtexcoord COMMAND gman_polygonmeshtexcoord)
set_tests_properties(polygonmeshtexcoord PROPERTIES
  LABELS integration)

# A polygon request's vertex or varying "N" shades each hit smoothly: blended
# across the hit's fan triangle, carried to camera space by the inverse
# transpose, oriented into the shader's hemisphere, and refused with one
# warning when its class or length is wrong. See
# tests/raypolygonvertexnormals_test.cpp.
add_executable(gman_raypolygonvertexnormals raypolygonvertexnormals_test.cpp)
target_link_libraries(gman_raypolygonvertexnormals PRIVATE gman gman_ray gman_internal_headers)

add_test(NAME raypolygonvertexnormals COMMAND gman_raypolygonvertexnormals)
set_tests_properties(raypolygonvertexnormals PROPERTIES
  LABELS integration)

# GMANPolygonMesh and its four factory functions: each request's own
# normalisation into faces and loops, its parameter-list sizing, every
# rejection rule, a missing "P", the degenerate shapes the factory still
# accepts, that a mesh owns its own copies, and the type's own
# constructibility. See tests/polygonmesh_test.cpp.
add_executable(gman_polygonmesh polygonmesh_test.cpp)
target_link_libraries(gman_polygonmesh PRIVATE gman gman_internal_headers)

add_test(NAME polygonmesh COMMAND gman_polygonmesh)
set_tests_properties(polygonmesh PROPERTIES
  LABELS integration)

# SubdivisionLevel: the Catmull-Clark step with creases, corners, holes and
# boundaries, facevarying values, limit points and side normals against closed
# forms and the input it refuses, and the arcs of drawn edges against its own
# limit. See tests/subdivision_test.cpp.
add_executable(gman_subdivision subdivision_test.cpp)
target_link_libraries(gman_subdivision PRIVATE gman gman_internal_headers)

add_test(NAME subdivision COMMAND gman_subdivision)
set_tests_properties(subdivision PROPERTIES
  LABELS unit)

# PixelScale and isSmoothOnScreen: the measure against edges built by hand and
# the level at which known cages are smooth. See
# tests/subdivisionscreen_test.cpp.
add_executable(gman_subdivisionscreen subdivisionscreen_test.cpp)
target_link_libraries(gman_subdivisionscreen PRIVATE gman gman_internal_headers)

add_test(NAME subdivisionscreen COMMAND gman_subdivisionscreen)
set_tests_properties(subdivisionscreen PROPERTIES
  LABELS unit)

# gman::subdivisionMesh: the surface of a 4 by 4 cage against the bicubic
# B-spline patch of its points, a creased cube, each value's storage class, the
# points of a mesh with facevarying values, each tag, the level the camera asks
# for and each request that gives no mesh. See tests/subdivisionmesh_test.cpp.
add_executable(gman_subdivisionmesh subdivisionmesh_test.cpp)
target_link_libraries(gman_subdivisionmesh PRIVATE gman gman_internal_headers)

add_test(NAME subdivisionmesh COMMAND gman_subdivisionmesh)
set_tests_properties(subdivisionmesh PROPERTIES
  LABELS unit)

# SubdivisionMesh from a RIB: every renderer draws a cage as the patch of its
# points, a creased cube as the plain one and a texture cut and wrapped by
# facevarying st without a seam, prints each warning and stop and draws
# samples/mug.rib and samples/dice.rib without a message. See
# tests/subdivisionrender_test.cpp.
add_executable(gman_subdivisionrender subdivisionrender_test.cpp)
target_link_libraries(gman_subdivisionrender PRIVATE gman TIFF::TIFF)
add_dependencies(gman_subdivisionrender gman_zbuffer gman_matte gman_paintedplastic gman_plastic)

set(GMAN_SUBDIVISIONRENDER_ZBUFFER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/subdivisionrender-zbuffer-run")
file(MAKE_DIRECTORY "${GMAN_SUBDIVISIONRENDER_ZBUFFER_WORKDIR}")

add_test(NAME subdivisionrender_zbuffer
  COMMAND gman_subdivisionrender $<TARGET_FILE:gman_cli>
                                 "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                                 "${CMAKE_SOURCE_DIR}/samples" gmanzbuffer
  WORKING_DIRECTORY "${GMAN_SUBDIVISIONRENDER_ZBUFFER_WORKDIR}")
set_tests_properties(subdivisionrender_zbuffer PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

if(GMAN_BUILD_RAYTRACER)
  add_dependencies(gman_subdivisionrender gman_raytracer)

  set(GMAN_SUBDIVISIONRENDER_RAYTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/subdivisionrender-raytracer-run")
  file(MAKE_DIRECTORY "${GMAN_SUBDIVISIONRENDER_RAYTRACER_WORKDIR}")

  add_test(NAME subdivisionrender_raytracer
    COMMAND gman_subdivisionrender $<TARGET_FILE:gman_cli>
                                   "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                                   "${CMAKE_SOURCE_DIR}/samples" gmanraytracer
    WORKING_DIRECTORY "${GMAN_SUBDIVISIONRENDER_RAYTRACER_WORKDIR}")
  set_tests_properties(subdivisionrender_raytracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

if(GMAN_BUILD_PATHTRACER)
  add_dependencies(gman_subdivisionrender gman_pathtracer)

  set(GMAN_SUBDIVISIONRENDER_PATHTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/subdivisionrender-pathtracer-run")
  file(MAKE_DIRECTORY "${GMAN_SUBDIVISIONRENDER_PATHTRACER_WORKDIR}")

  add_test(NAME subdivisionrender_pathtracer
    COMMAND gman_subdivisionrender $<TARGET_FILE:gman_cli>
                                   "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                                   "${CMAKE_SOURCE_DIR}/samples" gmanpathtracer
    WORKING_DIRECTORY "${GMAN_SUBDIVISIONRENDER_PATHTRACER_WORKDIR}")
  set_tests_properties(subdivisionrender_pathtracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# GMANRadiosityMesh: area (analytic and by convergence) and locate()'s own
# round trip. Linked against gman_radiosity_objects alone, with no
# gman_internal_headers: every header it includes is public, proving the
# mesh reaches nothing in libgman/.
add_executable(gman_radiositymesh radiositymesh_test.cpp)
target_link_libraries(gman_radiositymesh PRIVATE gman_radiosity_objects)

add_test(NAME radiositymesh COMMAND gman_radiositymesh)
set_tests_properties(radiositymesh PROPERTIES
  LABELS unit)

# GMANRadiosityMesh over a holed GeneralPolygon, a PointsPolygons mesh and
# a PointsGeneralPolygons face with a hole: element areas against the
# analytic outer-minus-hole area, node inside flags around a hole, and
# locate() against hits a GMANRayBVH reports on a mesh face. Then the groups
# of a mesh's small faces, through the mesh, the solver and the pass.
add_executable(gman_radiositypolygonmesh radiositypolygonmesh_test.cpp)
target_link_libraries(gman_radiositypolygonmesh PRIVATE gman_radiosity_objects gman_internal_headers)

add_test(NAME radiositypolygonmesh COMMAND gman_radiositypolygonmesh)
set_tests_properties(radiositypolygonmesh PROPERTIES
  LABELS integration)

# GMANRadiosityMesh's element accessors: getElementPrimitive against a
# GMANRayBVH hit, surfacePoint against a triangle, a holed polygon and a
# sphere's analytic density, and sameNode across a sphere's seam and poles,
# two coincident spheres and two faces of one mesh. Linked against
# gman_radiosity_objects alone.
add_executable(gman_radiositymeshaccessors radiositymeshaccessors_test.cpp)
target_link_libraries(gman_radiositymeshaccessors PRIVATE gman_radiosity_objects)

add_test(NAME radiositymeshaccessors COMMAND gman_radiositymeshaccessors)
set_tests_properties(radiositymeshaccessors PROPERTIES
  LABELS unit)

# GMANRadiositySolver against analytic answers: a closed sphere lit from
# inside, form-factor closure in a cube, transmission through a translucent
# square, two-sided squares, a sphere lit from outside beside a floor, a thin
# tube, direct light over an element's area, a floor with a card just before it,
# the bounce across a far gap, a closed cube listed from other corners, the stop,
# the time left, the shot cap, a dim cube beside a bright shape, light that grows,
# light that leaks into a sealed cube, a shape listed twice, a card pasted on a
# wall, a crate against a wall, faces that share an edge, a cloth card on a wall,
# the nodes on a crate's outline and bitwise identity across worker counts.
# Linked against gman_radiosity_objects alone.
add_executable(gman_radiositysolver radiositysolver_test.cpp)
target_link_libraries(gman_radiositysolver PRIVATE gman_radiosity_objects)

add_test(NAME radiositysolver COMMAND gman_radiositysolver)
set_tests_properties(radiositysolver PROPERTIES
  LABELS integration)

# Counts GMANRadiosityMesh::build's own resolution-search evaluations for
# one primitive driven to kMaxDivisions, and bounds them well below a
# one-step linear search's cubic cost.
add_executable(gman_radiositymeshcost radiositymeshcost_test.cpp)
target_link_libraries(gman_radiositymeshcost PRIVATE gman_radiosity_objects)

add_test(NAME radiositymeshcost COMMAND gman_radiositymeshcost)
set_tests_properties(radiositymeshcost PROPERTIES
  LABELS unit)

# GMANRadiosityPass against a reference built from the same public
# functions it uses internally, over a right-triangle floor with a hole
# and a square wall meeting one of its legs, plus a sphere. Needs only
# gman_radiosity_objects, but solves several times; guarded by
# GMAN_BUILD_RADIOSITY alone, which defaults on.
if(GMAN_BUILD_RADIOSITY)
  add_executable(gman_radiositypass radiositypass_test.cpp)
  target_link_libraries(gman_radiositypass PRIVATE gman_radiosity_objects)

  add_test(NAME radiositypass COMMAND gman_radiositypass)
  set_tests_properties(radiositypass PROPERTIES
    LABELS integration)

  # The ray tracer renders its rows through gman::parallelFor: an image
  # byte-identical at one, three and eight workers, direct and through the
  # radiosity pass, the worker each row ran on, a wall lit by one disk emitter
  # in an image byte-identical at the same worker counts, a scene lit by a
  # translucent sheet's glow likewise, and a disk emitter whose radiance holds
  # a NaN adding nothing. Loads libradiosity.so, so it sits in this block. See
  # tests/raytracerthreads_test.cpp.
  add_executable(gman_raytracerthreads raytracerthreads_test.cpp)
  target_link_libraries(gman_raytracerthreads PRIVATE gman gman_internal_headers gman_raytracer_objects)
  add_dependencies(gman_raytracerthreads gman_radiosity gman_matte gman_mirror gman_translucent)

  add_test(NAME raytracerthreads COMMAND gman_raytracerthreads)
  set_tests_properties(raytracerthreads PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# `gman -r gmanraytracer` renders tests/rib/radiositylamp.rib, a box lit by one
# disk lamp, with the radiosity pass and reads it within 6% of the path tracer.
# See tests/radiositylamp_test.cpp.
if(GMAN_BUILD_RAYTRACER AND GMAN_BUILD_PATHTRACER AND GMAN_BUILD_RADIOSITY)
  add_executable(gman_radiositylamp radiositylamp_test.cpp)
  target_link_libraries(gman_radiositylamp PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_radiositylamp gman_raytracer gman_pathtracer gman_radiosity gman_matte)

  set(GMAN_RADIOSITYLAMP_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/radiositylamp-run")
  file(MAKE_DIRECTORY "${GMAN_RADIOSITYLAMP_WORKDIR}")

  add_test(NAME radiositylamp
    COMMAND gman_radiositylamp $<TARGET_FILE:gman_cli>
                               "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_RADIOSITYLAMP_WORKDIR}")
  set_tests_properties(radiositylamp PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# `gman -r gmanraytracer` renders tests/rib/radiositycloth.rib, a room lit by the sun through a
# cloth window, with the radiosity pass and reads it within 7% of the path tracer. See
# tests/radiositycloth_test.cpp.
if(GMAN_BUILD_RAYTRACER AND GMAN_BUILD_PATHTRACER AND GMAN_BUILD_RADIOSITY)
  add_executable(gman_radiositycloth radiositycloth_test.cpp)
  target_link_libraries(gman_radiositycloth PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_radiositycloth gman_raytracer gman_pathtracer gman_radiosity gman_matte gman_translucent)

  set(GMAN_RADIOSITYCLOTH_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/radiositycloth-run")
  file(MAKE_DIRECTORY "${GMAN_RADIOSITYCLOTH_WORKDIR}")

  add_test(NAME radiositycloth
    COMMAND gman_radiositycloth $<TARGET_FILE:gman_cli>
                                "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_RADIOSITYCLOTH_WORKDIR}")
  set_tests_properties(radiositycloth PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# R5c deferral: the spindle and horn torus (minorradius >= majorradius), a
# second inverse mapping no fixture in this tree needs yet. Pins the wanted
# behavior; WILL_FAIL until the second inverse mapping is implemented.
add_executable(gman_torusspindle torusspindle_test.cpp)
target_link_libraries(gman_torusspindle PRIVATE gman gman_ray)

add_test(NAME torusspindle COMMAND gman_torusspindle)
set_tests_properties(torusspindle PROPERTIES
  WILL_FAIL TRUE
  LABELS unit)

# Ray tracer core, unit 3: GMANRayPrimitiveFactory::getRSSphere builds a
# GMANRaySphere holding its parameters and a copied transform, linked
# against gman_ray, where GMANRayPrimitiveFactory and GMANRaySphere
# both live.
add_executable(gman_rayprimitivefactory rayprimitivefactory_test.cpp)
target_link_libraries(gman_rayprimitivefactory PRIVATE gman gman_ray)

add_test(NAME rayprimitivefactory COMMAND gman_rayprimitivefactory)
set_tests_properties(rayprimitivefactory PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# GMANRayPrimitiveFactory::getRSPatch and getRSPatchMesh tessellate each request
# into a watertight triangle mesh over the z-buffer's own dice grid. See
# tests/raypatch_test.cpp.
add_executable(gman_raypatch raypatch_test.cpp)
target_link_libraries(gman_raypatch PRIVATE gman gman_ray)

add_test(NAME raypatch COMMAND gman_raypatch)
set_tests_properties(raypatch PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# GMANRaytraceRenderer::getDepth, linked against gman_raytracer_objects,
# which still compiles GMANRaytraceRenderer itself. A default
# GMANAttributes loads libmatte.so by bare name, so this carries the
# same ENVIRONMENT as gman_rayprimitivefactory.
add_executable(gman_raydepth raydepth_test.cpp)
target_link_libraries(gman_raydepth PRIVATE gman gman_internal_headers gman_raytracer_objects)

add_test(NAME raydepth COMMAND gman_raydepth)
set_tests_properties(raydepth PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

add_executable(gman_zbufferdepth zbufferdepth_test.cpp
  "${CMAKE_SOURCE_DIR}/renderers/zbuffer/gmanzbufferrenderer.cpp")
target_include_directories(gman_zbufferdepth PRIVATE "${CMAKE_SOURCE_DIR}/renderers/zbuffer")
target_link_libraries(gman_zbufferdepth PRIVATE gman gman_internal_headers gman_raster)
add_dependencies(gman_zbufferdepth gman_matte)

add_test(NAME zbufferdepth COMMAND gman_zbufferdepth)
set_tests_properties(zbufferdepth PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# GMANRayOccluder::transmission, linked against gman_ray, where
# GMANRayOccluder lives; carries raydepth's own ENVIRONMENT for the
# same reason too.
add_executable(gman_rayoccluder rayoccluder_test.cpp)
target_link_libraries(gman_rayoccluder PRIVATE gman gman_ray)

add_test(NAME rayoccluder COMMAND gman_rayoccluder)
set_tests_properties(rayoccluder PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# gman::blockerTransmittance's factor (1 - c) + c * T per channel off a real
# hit, c from the shader's opacity and T from its dielectric lobe; a
# null-shader appearance gives 1 - Os, gman::clampCoverage reads a NaN as
# opaque. See tests/blockertransmittance_test.cpp.
add_executable(gman_blockertransmittance blockertransmittance_test.cpp)
target_link_libraries(gman_blockertransmittance PRIVATE gman gman_ray)

add_test(NAME blockertransmittance COMMAND gman_blockertransmittance)
set_tests_properties(blockertransmittance PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# The diffuse transmitters that gman::blockerTransmittance, gman::shadowWalk and
# GMANRayOccluder::walk report across disks and a mesh with in-test shaders. See
# tests/shadowcrossing_test.cpp.
add_executable(gman_shadowcrossing shadowcrossing_test.cpp)
target_link_libraries(gman_shadowcrossing PRIVATE gman gman_ray)

add_test(NAME shadowcrossing COMMAND gman_shadowcrossing)
set_tests_properties(shadowcrossing PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# The self-shadow sweep -- every ray primitive, at every scale and
# placement, through its own real intersect() and
# GMANRayOccluder::transmission, linked against gman_ray, where both
# live. Carries raydepth's own ENVIRONMENT for the same reason too.
add_executable(gman_selfshadowsweep selfshadowsweep_test.cpp)
target_link_libraries(gman_selfshadowsweep PRIVATE gman gman_ray)

add_test(NAME selfshadowsweep COMMAND gman_selfshadowsweep)
set_tests_properties(selfshadowsweep PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# The contact gap -- a small receiver (M ~ max|P|) shadows at a gap the
# old offset hid, a large receiver (M >> max|P|) keeps its own contact
# under the ceiling, linked against gman_ray, where GMANRayOccluder
# lives. Carries raydepth's own ENVIRONMENT for the same reason too.
add_executable(gman_contactgap contactgap_test.cpp)
target_link_libraries(gman_contactgap PRIVATE gman gman_ray)

add_test(NAME contactgap COMMAND gman_contactgap)
set_tests_properties(contactgap PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# GMANRayTracer -- background on a miss, single-hit shading matching
# gman::shade directly, the self-shadow offset applied to a traced ray, chains
# of rays ended by their weight and their depth, and partly opaque layers along
# a traced ray composited front to back. Linked and carries the ENVIRONMENT
# rayoccluder above does, for the same reasons.
add_executable(gman_raytrace raytrace_test.cpp)
target_link_libraries(gman_raytrace PRIVATE gman gman_internal_headers gman_raytracer_objects)

add_test(NAME raytrace COMMAND gman_raytrace)
set_tests_properties(raytrace PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# GMANRayTracer::shadeHit's direct light: a shader without definesBSDF() shades
# as gman::shade does, and one that defines its BSDF takes every light with a
# direction through it. See tests/raytracerdirectlight_test.cpp.
add_executable(gman_raytracerdirectlight raytracerdirectlight_test.cpp)
target_link_libraries(gman_raytracerdirectlight PRIVATE gman gman_internal_headers gman_raytracer_objects)

add_test(NAME raytracerdirectlight COMMAND gman_raytracerdirectlight)
set_tests_properties(raytracerdirectlight PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# GMANRayTracer::shadeHit on a glossy surface under area emitters keeps the mean of the quadrature
# over each emitter with little noise. See tests/raytracerglosslamp_test.cpp.
add_executable(gman_raytracerglosslamp raytracerglosslamp_test.cpp)
target_link_libraries(gman_raytracerglosslamp PRIVATE gman gman_internal_headers gman_raytracer_objects)

add_test(NAME raytracerglosslamp COMMAND gman_raytracerglosslamp)
set_tests_properties(raytracerglosslamp PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# GMANRayTracer::shadeHit gathers the glow of a diffuse transmitter for a hit of a shader that
# defines its BSDF, as its closed form, from the far side of the sheet alone, at the sheet's
# coverage and through the surfaces before it. See tests/raytracergather_test.cpp.
add_executable(gman_raytracergather raytracergather_test.cpp)
target_link_libraries(gman_raytracergather PRIVATE gman gman_internal_headers gman_raytracer_objects)

add_test(NAME raytracergather COMMAND gman_raytracergather)
set_tests_properties(raytracergather PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# GMANRayTracer::shadeHit lights plastic and metal by the closed form of their
# lobes. It loads both plugins, and the path tracer's include directory serves
# tests/pathtracerscene.h's loader. See tests/raytracerlobes_test.cpp.
add_executable(gman_raytracerlobes raytracerlobes_test.cpp)
target_link_libraries(gman_raytracerlobes PRIVATE gman gman_internal_headers gman_raytracer_objects)
target_include_directories(gman_raytracerlobes PRIVATE
  $<TARGET_PROPERTY:gman_pathtracer_objects,INTERFACE_INCLUDE_DIRECTORIES>)
add_dependencies(gman_raytracerlobes gman_metal gman_plastic)

add_test(NAME raytracerlobes COMMAND gman_raytracerlobes)
set_tests_properties(raytracerlobes PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# R-transparency proof, check 5: the composite's own layer cap and the depth
# and alpha a composited sample keeps, linked against gman_raytracer_objects,
# which still compiles GMANRaytraceRenderer itself; carries raydepth's own
# ENVIRONMENT for the same reason too.
add_executable(gman_compositelayercap compositelayercap_test.cpp)
target_link_libraries(gman_compositelayercap PRIVATE gman gman_internal_headers gman_raytracer_objects)

add_test(NAME compositelayercap COMMAND gman_compositelayercap)
set_tests_properties(compositelayercap PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# GMANRayOccluder::transmission's own iteration cap, linked against
# gman_ray, where GMANRayOccluder lives. Carries raydepth's own
# ENVIRONMENT for the same reason too. See
# coincidenttransmission_test.cpp's own comment.
add_executable(gman_coincidenttransmission coincidenttransmission_test.cpp)
target_link_libraries(gman_coincidenttransmission PRIVATE gman gman_ray)

add_test(NAME coincidenttransmission COMMAND gman_coincidenttransmission)
set_tests_properties(coincidenttransmission PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# Two close, camera-facing transparent disks, linked against
# gman_raytracer_objects, which still compiles GMANRaytraceRenderer
# itself; carries raydepth's own ENVIRONMENT for the same reason too.
# See closetransparentstack_test.cpp's own comment.
add_executable(gman_closetransparentstack closetransparentstack_test.cpp)
target_link_libraries(gman_closetransparentstack PRIVATE gman gman_internal_headers gman_raytracer_objects)

add_test(NAME closetransparentstack COMMAND gman_closetransparentstack)
set_tests_properties(closetransparentstack PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# A grazing transparent hit, linked against gman_raytracer_objects,
# which still compiles GMANRaytraceRenderer itself; carries raydepth's
# own ENVIRONMENT for the same reason too. See
# grazingtransparent_test.cpp's own comment.
add_executable(gman_grazingtransparent grazingtransparent_test.cpp)
target_link_libraries(gman_grazingtransparent PRIVATE gman gman_internal_headers gman_raytracer_objects)

add_test(NAME grazingtransparent COMMAND gman_grazingtransparent)
set_tests_properties(grazingtransparent PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# `gman -r gmanraytracer` renders tests/rib/r4_raytracer.rib to a round,
# plastic-shaded sphere matching a checked-in golden image and differing
# from the z-buffer's own render of the same scene. Registered only when
# the plugin builds, since `-r gmanraytracer` has nothing to load
# otherwise.
if(GMAN_BUILD_RAYTRACER)
  add_executable(gman_rayrender rayrender_test.cpp)
  target_link_libraries(gman_rayrender PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_rayrender gman_raytracer)

  set(GMAN_RAYRENDER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/rayrender-run")
  file(MAKE_DIRECTORY "${GMAN_RAYRENDER_WORKDIR}")

  add_test(NAME rayrender
    COMMAND gman_rayrender $<TARGET_FILE:gman_cli>
                           "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_RAYRENDER_WORKDIR}")
  set_tests_properties(rayrender PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)

  # DefaultBGColor is the RISpec's black: an ambient-only scene with a
  # small sphere leaves every corner of an 8x8 frame uncovered, reading
  # exactly (0, 0, 0) under both renderers. See tests/backgroundcolor_test.cpp.
  add_executable(gman_backgroundcolor backgroundcolor_test.cpp)
  target_link_libraries(gman_backgroundcolor PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_backgroundcolor gman_raytracer)

  set(GMAN_BACKGROUNDCOLOR_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/backgroundcolor-run")
  file(MAKE_DIRECTORY "${GMAN_BACKGROUNDCOLOR_WORKDIR}")

  add_test(NAME backgroundcolor
    COMMAND gman_backgroundcolor $<TARGET_FILE:gman_cli>
    WORKING_DIRECTORY "${GMAN_BACKGROUNDCOLOR_WORKDIR}")
  set_tests_properties(backgroundcolor PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)

  # `gman -r gmanraytracer` renders tests/rib/r5a_disk.rib, a
  # partial-thetamax disk, matching a checked-in golden image. See
  # tests/diskrayrender_test.cpp.
  add_executable(gman_diskrayrender diskrayrender_test.cpp)
  target_link_libraries(gman_diskrayrender PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_diskrayrender gman_raytracer)

  set(GMAN_DISKRAYRENDER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/diskrayrender-run")
  file(MAKE_DIRECTORY "${GMAN_DISKRAYRENDER_WORKDIR}")

  add_test(NAME diskrayrender
    COMMAND gman_diskrayrender $<TARGET_FILE:gman_cli>
                               "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_DISKRAYRENDER_WORKDIR}")
  set_tests_properties(diskrayrender PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)

  # `gman -r gmanraytracer` renders tests/rib/r5b_quadrics.rib,
  # a cylinder, cone, paraboloid and hyperboloid in two rows, matching a
  # checked-in golden image. See tests/quadricsrayrender_test.cpp.
  add_executable(gman_quadricsrayrender quadricsrayrender_test.cpp)
  target_link_libraries(gman_quadricsrayrender PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_quadricsrayrender gman_raytracer)

  set(GMAN_QUADRICSRAYRENDER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/quadricsrayrender-run")
  file(MAKE_DIRECTORY "${GMAN_QUADRICSRAYRENDER_WORKDIR}")

  add_test(NAME quadricsrayrender
    COMMAND gman_quadricsrayrender $<TARGET_FILE:gman_cli>
                                   "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_QUADRICSRAYRENDER_WORKDIR}")
  set_tests_properties(quadricsrayrender PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)

  # `gman -r gmanraytracer` renders tests/rib/r8_mirror.rib -- a mirror
  # sphere reflecting a sphere placed behind the camera -- matching a
  # checked-in golden image, and the reflected colour appears nowhere in
  # tests/rib/r8_mirror_matte.rib's render, the same scene with the
  # mirror sphere replaced by matte. See tests/mirrorrayrender_test.cpp.
  add_executable(gman_mirrorrayrender mirrorrayrender_test.cpp)
  target_link_libraries(gman_mirrorrayrender PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_mirrorrayrender gman_raytracer gman_mirror gman_matte)

  set(GMAN_MIRRORRAYRENDER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/mirrorrayrender-run")
  file(MAKE_DIRECTORY "${GMAN_MIRRORRAYRENDER_WORKDIR}")

  add_test(NAME mirrorrayrender
    COMMAND gman_mirrorrayrender $<TARGET_FILE:gman_cli>
                                 "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_MIRRORRAYRENDER_WORKDIR}")
  set_tests_properties(mirrorrayrender PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)

  # `gman -r gmanraytracer` renders tests/rib/r8_glass.rib -- a glass
  # sphere in front of a two-tone backdrop -- matching a checked-in
  # golden image, and a horizontal scanline through the sphere shows the
  # backdrop's edge displaced from its unrefracted raster x. See
  # tests/glassrayrender_test.cpp.
  add_executable(gman_glassrayrender glassrayrender_test.cpp)
  target_link_libraries(gman_glassrayrender PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_glassrayrender gman_raytracer gman_glass gman_matte)

  set(GMAN_GLASSRAYRENDER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/glassrayrender-run")
  file(MAKE_DIRECTORY "${GMAN_GLASSRAYRENDER_WORKDIR}")

  add_test(NAME glassrayrender
    COMMAND gman_glassrayrender $<TARGET_FILE:gman_cli>
                                "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_GLASSRAYRENDER_WORKDIR}")
  set_tests_properties(glassrayrender PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)

  # `gman -r gmanraytracer` renders tests/rib/indirectseam_*.rib: Option
  # "render" "string indirect" naming constantindirect brightens a matte
  # sphere by exactly that module's constant, a missing pass changes
  # nothing, clearing the name undoes it, and the pass reaches a mirror's
  # reflected hit too. See tests/indirectrender_test.cpp.
  add_executable(gman_indirectrender indirectrender_test.cpp)
  target_link_libraries(gman_indirectrender PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_indirectrender gman_raytracer gman_matte gman_mirror gman_constantindirect)

  set(GMAN_INDIRECTRENDER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/indirectrender-run")
  file(MAKE_DIRECTORY "${GMAN_INDIRECTRENDER_WORKDIR}")

  add_test(NAME indirectrender
    COMMAND gman_indirectrender $<TARGET_FILE:gman_cli>
                                "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_INDIRECTRENDER_WORKDIR}")
  set_tests_properties(indirectrender PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)

  # `gman -r gmanraytracer` renders tests/rib/radiosity_box*.rib and
  # tests/rib/radiosity_sphere*.rib: the radiosity pass brightens a closed
  # box's shadowed side without ever dimming a pixel, two renders of
  # that scene are byte-identical, and a lone sphere renders exactly as it
  # does with no pass at all. Needs the plugin itself, guarded by
  # GMAN_BUILD_RADIOSITY alone. See tests/radiosityrender_test.cpp.
  if(GMAN_BUILD_RADIOSITY)
    add_executable(gman_radiosityrender radiosityrender_test.cpp)
    target_link_libraries(gman_radiosityrender PRIVATE gman TIFF::TIFF)
    add_dependencies(gman_radiosityrender gman_raytracer gman_radiosity gman_matte)

    set(GMAN_RADIOSITYRENDER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/radiosityrender-run")
    file(MAKE_DIRECTORY "${GMAN_RADIOSITYRENDER_WORKDIR}")

    add_test(NAME radiosityrender
      COMMAND gman_radiosityrender $<TARGET_FILE:gman_cli>
                                   "${CMAKE_CURRENT_SOURCE_DIR}/rib"
      WORKING_DIRECTORY "${GMAN_RADIOSITYRENDER_WORKDIR}")
    set_tests_properties(radiosityrender PROPERTIES
      ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
      LABELS integration)

    # `gman -r gmanraytracer` renders tests/rib/cornellbox.rib and
    # tests/rib/cornellbox_direct.rib: the radiosity pass bleeds colour
    # from each side wall onto the back wall beside it, and naming no pass
    # leaves the back wall symmetric. See tests/cornellbox_test.cpp.
    add_executable(gman_cornellbox cornellbox_test.cpp)
    target_link_libraries(gman_cornellbox PRIVATE gman TIFF::TIFF)
    add_dependencies(gman_cornellbox gman_raytracer gman_radiosity gman_matte)

    set(GMAN_CORNELLBOX_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/cornellbox-run")
    file(MAKE_DIRECTORY "${GMAN_CORNELLBOX_WORKDIR}")

    add_test(NAME cornellbox
      COMMAND gman_cornellbox $<TARGET_FILE:gman_cli>
                             "${CMAKE_CURRENT_SOURCE_DIR}/rib"
      WORKING_DIRECTORY "${GMAN_CORNELLBOX_WORKDIR}")
    set_tests_properties(cornellbox PROPERTIES
      ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
      LABELS integration)

    # `gman --radiosity` reflects the bounce with Kd: tests/rib/indirectkd.rib's
    # Kd 0 walls stay black whatever their Ka, and tests/rib/indirectkdka.rib's
    # Kd 0.5 walls read the same with Ka at 1 and 6.25 as at 0. See
    # tests/indirectkd_test.cpp.
    add_executable(gman_indirectkd indirectkd_test.cpp)
    target_link_libraries(gman_indirectkd PRIVATE gman TIFF::TIFF)
    add_dependencies(gman_indirectkd gman_raytracer gman_radiosity gman_matte)

    set(GMAN_INDIRECTKD_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/indirectkd-run")
    file(MAKE_DIRECTORY "${GMAN_INDIRECTKD_WORKDIR}")

    add_test(NAME indirectkd
      COMMAND gman_indirectkd $<TARGET_FILE:gman_cli>
                              "${CMAKE_CURRENT_SOURCE_DIR}/rib"
      WORKING_DIRECTORY "${GMAN_INDIRECTKD_WORKDIR}")
    set_tests_properties(indirectkd PROPERTIES
      ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
      LABELS integration)

    # `gman -r gmanraytracer` renders tests/rib/radiositywindow.rib,
    # tests/rib/radiositywindow_opaque.rib and
    # tests/rib/radiositywindow_direct.rib: the radiosity pass, not the
    # ray tracer's own direct-light transmission through the window
    # pane, brightens a ceiling that a downward-aimed distantlight cannot
    # reach directly. See tests/radiositywindow_test.cpp.
    add_executable(gman_radiositywindow radiositywindow_test.cpp)
    target_link_libraries(gman_radiositywindow PRIVATE gman TIFF::TIFF)
    add_dependencies(gman_radiositywindow gman_raytracer gman_radiosity gman_matte)

    set(GMAN_RADIOSITYWINDOW_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/radiositywindow-run")
    file(MAKE_DIRECTORY "${GMAN_RADIOSITYWINDOW_WORKDIR}")

    add_test(NAME radiositywindow
      COMMAND gman_radiositywindow $<TARGET_FILE:gman_cli>
                                   "${CMAKE_CURRENT_SOURCE_DIR}/rib"
      WORKING_DIRECTORY "${GMAN_RADIOSITYWINDOW_WORKDIR}")
    set_tests_properties(radiositywindow PROPERTIES
      ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
      LABELS integration)

    # `gman -r gmanraytracer` renders tests/rib/radiosity_rim.rib, the
    # lower-left rim of a matte sphere in a lit room: the pass picks each
    # element's side from the hit's own normal, so the rim shows no black
    # arc where the diced facet's chord normal falls across the ray. See
    # tests/radiosityrim_test.cpp.
    add_executable(gman_radiosityrim radiosityrim_test.cpp)
    target_link_libraries(gman_radiosityrim PRIVATE gman TIFF::TIFF)
    add_dependencies(gman_radiosityrim gman_raytracer gman_radiosity gman_matte)

    set(GMAN_RADIOSITYRIM_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/radiosityrim-run")
    file(MAKE_DIRECTORY "${GMAN_RADIOSITYRIM_WORKDIR}")

    add_test(NAME radiosityrim
      COMMAND gman_radiosityrim $<TARGET_FILE:gman_cli>
                                "${CMAKE_CURRENT_SOURCE_DIR}/rib"
      WORKING_DIRECTORY "${GMAN_RADIOSITYRIM_WORKDIR}")
    set_tests_properties(radiosityrim PROPERTIES
      ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
      LABELS integration)
  endif()

  # `gman -r gmanraytracer` renders tests/rib/r5c_torus.rib, a
  # full torus tilted so its hole shows and a partial torus, matching a
  # checked-in golden image. See tests/torusrayrender_test.cpp.
  add_executable(gman_torusrayrender torusrayrender_test.cpp)
  target_link_libraries(gman_torusrayrender PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_torusrayrender gman_raytracer)

  set(GMAN_TORUSRAYRENDER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/torusrayrender-run")
  file(MAKE_DIRECTORY "${GMAN_TORUSRAYRENDER_WORKDIR}")

  add_test(NAME torusrayrender
    COMMAND gman_torusrayrender $<TARGET_FILE:gman_cli>
                                "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_TORUSRAYRENDER_WORKDIR}")
  set_tests_properties(torusrayrender PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)

  # `gman -r gmanraytracer` renders tests/rib/r5a_polygon.rib, a
  # camera-facing pentagon, matching a checked-in golden image. See
  # tests/polygonrayrender_test.cpp.
  add_executable(gman_polygonrayrender polygonrayrender_test.cpp)
  target_link_libraries(gman_polygonrayrender PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_polygonrayrender gman_raytracer)

  set(GMAN_POLYGONRAYRENDER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/polygonrayrender-run")
  file(MAKE_DIRECTORY "${GMAN_POLYGONRAYRENDER_WORKDIR}")

  add_test(NAME polygonrayrender
    COMMAND gman_polygonrayrender $<TARGET_FILE:gman_cli>
                                  "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_POLYGONRAYRENDER_WORKDIR}")
  set_tests_properties(polygonrayrender PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)

  # `gman -r gmanraytracer` renders tests/rib/raypolygonseam.rib, an
  # open-front box whose ceiling and right wall share an edge on the screen
  # diagonal, with every pixel opaque. See
  # tests/raypolygonseamrender_test.cpp.
  add_executable(gman_raypolygonseamrender raypolygonseamrender_test.cpp)
  target_link_libraries(gman_raypolygonseamrender PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_raypolygonseamrender gman_raytracer)

  set(GMAN_RAYPOLYGONSEAMRENDER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/raypolygonseamrender-run")
  file(MAKE_DIRECTORY "${GMAN_RAYPOLYGONSEAMRENDER_WORKDIR}")

  add_test(NAME raypolygonseamrender
    COMMAND gman_raypolygonseamrender $<TARGET_FILE:gman_cli>
                                      "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_RAYPOLYGONSEAMRENDER_WORKDIR}")
  set_tests_properties(raypolygonseamrender PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)

  # The same tests/rib/r5a_polygon.rib fixture, rendered by both
  # renderers, which may disagree only along the silhouette edge. See
  # tests/polygonzbuffer_test.cpp.
  add_executable(gman_polygonzbuffer polygonzbuffer_test.cpp)
  target_link_libraries(gman_polygonzbuffer PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_polygonzbuffer gman_raytracer)

  set(GMAN_POLYGONZBUFFER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/polygonzbuffer-run")
  file(MAKE_DIRECTORY "${GMAN_POLYGONZBUFFER_WORKDIR}")

  add_test(NAME polygonzbuffer
    COMMAND gman_polygonzbuffer $<TARGET_FILE:gman_cli>
                                "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_POLYGONZBUFFER_WORKDIR}")
  set_tests_properties(polygonzbuffer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)

  # GMANRayPolygon::intersect resolves and interpolates "st" the way
  # GMANRasterPrimitiveFactory's own polygon rule does: pinned against the
  # checker texture's own texels, then cross-checked against the z-buffer's
  # own polygon output on a texture affine in (s, t). See
  # tests/polygonstparity_test.cpp.
  add_executable(gman_polygonstparity polygonstparity_test.cpp)
  target_link_libraries(gman_polygonstparity PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_polygonstparity gman_raytracer)

  set(GMAN_POLYGONSTPARITY_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/polygonstparity-run")
  file(MAKE_DIRECTORY "${GMAN_POLYGONSTPARITY_WORKDIR}")

  add_test(NAME polygonstparity
    COMMAND gman_polygonstparity $<TARGET_FILE:gman_cli>
                                 "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_POLYGONSTPARITY_WORKDIR}")
  set_tests_properties(polygonstparity PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)

  # GeneralPolygon, PointsPolygons and PointsGeneralPolygons render with
  # the z-buffer's own coverage -- tests/rib/generalpolygon_hole_twin.rib,
  # pointsgeneralpolygons_hole.rib, pointspolygons_cube.rib and
  # pointspolygons_textured.rib, each rendered under both renderers and
  # compared pixel by pixel on alpha coverage. See
  # tests/polygonraycoverage_test.cpp.
  add_executable(gman_polygonraycoverage polygonraycoverage_test.cpp)
  target_link_libraries(gman_polygonraycoverage PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_polygonraycoverage gman_raytracer)

  set(GMAN_POLYGONRAYCOVERAGE_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/polygonraycoverage-run")
  file(MAKE_DIRECTORY "${GMAN_POLYGONRAYCOVERAGE_WORKDIR}")

  add_test(NAME polygonraycoverage
    COMMAND gman_polygonraycoverage $<TARGET_FILE:gman_cli>
                                    "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_POLYGONRAYCOVERAGE_WORKDIR}")
  set_tests_properties(polygonraycoverage PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)

  # tests/rib/shadow.rib -- a small sphere between a distant light and a
  # large receiver -- casts a shadow a checked-in golden pins, and one
  # pixel inside it holds two further relations against
  # shadow_nolight.rib and shadow_noblocker.rib. See
  # shadowrender_test.cpp's own comment.
  add_executable(gman_shadowrender shadowrender_test.cpp)
  target_link_libraries(gman_shadowrender PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_shadowrender gman_raytracer)

  set(GMAN_SHADOWRENDER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/shadowrender-run")
  file(MAKE_DIRECTORY "${GMAN_SHADOWRENDER_WORKDIR}")

  add_test(NAME shadowrender
    COMMAND gman_shadowrender $<TARGET_FILE:gman_cli>
                              "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_SHADOWRENDER_WORKDIR}")
  set_tests_properties(shadowrender PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)

  # R-transparency proof, checks 2-3: tests/rib/transparency_composite.rib
  # -- a semi-transparent square over a larger opaque one -- matches a
  # checked-in golden, and its centre pixel holds two further relations
  # against transparency_front_alone.rib, transparency_front_opaque.rib
  # and transparency_back_alone.rib. See transparencyrender_test.cpp's own
  # comment.
  add_executable(gman_transparencyrender transparencyrender_test.cpp)
  target_link_libraries(gman_transparencyrender PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_transparencyrender gman_raytracer)

  set(GMAN_TRANSPARENCYRENDER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/transparencyrender-run")
  file(MAKE_DIRECTORY "${GMAN_TRANSPARENCYRENDER_WORKDIR}")

  add_test(NAME transparencyrender
    COMMAND gman_transparencyrender $<TARGET_FILE:gman_cli>
                                    "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_TRANSPARENCYRENDER_WORKDIR}")
  set_tests_properties(transparencyrender PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)

  # R-transparency proof, check 4: tests/rib/transparencyshadow_none.rib,
  # transparencyshadow_one.rib, transparencyshadow_two.rib and
  # transparencyshadow_opaque.rib share one receiver and one light; the
  # shadowed pixel reads strictly none > one > two > opaque, each gap
  # wider than GOLDEN_CHANNEL_TOL. See
  # transparencyshadowrender_test.cpp's own comment.
  add_executable(gman_transparencyshadowrender transparencyshadowrender_test.cpp)
  target_link_libraries(gman_transparencyshadowrender PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_transparencyshadowrender gman_raytracer)

  set(GMAN_TRANSPARENCYSHADOWRENDER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/transparencyshadowrender-run")
  file(MAKE_DIRECTORY "${GMAN_TRANSPARENCYSHADOWRENDER_WORKDIR}")

  add_test(NAME transparencyshadowrender
    COMMAND gman_transparencyshadowrender $<TARGET_FILE:gman_cli>
                                          "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_TRANSPARENCYSHADOWRENDER_WORKDIR}")
  set_tests_properties(transparencyshadowrender PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)

  # tests/rib/contactshadow.rib -- a thin vertical blocker resting on a
  # horizontal floor at gap 0.001 -- against contactshadow_noblocker.rib,
  # pinning that the receiver strip beside the blocker's base darkens
  # once the shadow ray's origin offset lands. See
  # contactshadow_test.cpp's own comment.
  add_executable(gman_contactshadow contactshadow_test.cpp)
  target_link_libraries(gman_contactshadow PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_contactshadow gman_raytracer)

  set(GMAN_CONTACTSHADOW_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/contactshadow-run")
  file(MAKE_DIRECTORY "${GMAN_CONTACTSHADOW_WORKDIR}")

  add_test(NAME contactshadow
    COMMAND gman_contactshadow $<TARGET_FILE:gman_cli>
                               "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_CONTACTSHADOW_WORKDIR}")
  set_tests_properties(contactshadow PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)

  # tests/rib/acnesphere_x1.rib, acnesphere_x1000.rib and
  # acnesphere_xsmall.rib -- one lit sphere at three scales -- pinning
  # that self-shadow acne is scale-independent and that no pixel inside
  # the silhouette dips below both its horizontal neighbors. See
  # acnesphere_test.cpp's own comment.
  add_executable(gman_acnesphere acnesphere_test.cpp)
  target_link_libraries(gman_acnesphere PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_acnesphere gman_raytracer)

  set(GMAN_ACNESPHERE_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/acnesphere-run")
  file(MAKE_DIRECTORY "${GMAN_ACNESPHERE_WORKDIR}")

  add_test(NAME acnesphere
    COMMAND gman_acnesphere $<TARGET_FILE:gman_cli>
                            "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_ACNESPHERE_WORKDIR}")
  set_tests_properties(acnesphere PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)

  # tests/rib/surfaceparameters_two_surfaces.rib,
  # surfaceparameters_restored.rib and surfaceparameters_default.rib pin
  # that every surface shades with its own RiSurface's parameter list, one
  # fixture per form of the defect. See surfaceparameters_test.cpp's own
  # comment.
  add_executable(gman_surfaceparameters surfaceparameters_test.cpp)
  target_link_libraries(gman_surfaceparameters PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_surfaceparameters gman_raytracer)

  set(GMAN_SURFACEPARAMETERS_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/surfaceparameters-run")
  file(MAKE_DIRECTORY "${GMAN_SURFACEPARAMETERS_WORKDIR}")

  add_test(NAME surfaceparameters
    COMMAND gman_surfaceparameters $<TARGET_FILE:gman_cli>
                                   "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_SURFACEPARAMETERS_WORKDIR}")
  set_tests_properties(surfaceparameters PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)

  # Coverage-alpha proof: `gman -r gmanzbuffer` (default) and `-r
  # gmanraytracer` each track per-sample coverage into OutputTIFF's own
  # alpha byte -- an uncovered pixel reads 0, a fully-covered bright pixel
  # reads 255, a silhouette-straddling pixel reads an intermediate value
  # tracking its own colour-implied coverage fraction, and a uniformly
  # semi-transparent surface's pixel reads its own Opacity, every asserted
  # pixel's RGB at or below its own alpha. See coveragealpha_test.cpp's own
  # comment.
  add_executable(gman_coveragealpha coveragealpha_test.cpp)
  target_link_libraries(gman_coveragealpha PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_coveragealpha gman_raytracer)

  set(GMAN_COVERAGEALPHA_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/coveragealpha-run")
  file(MAKE_DIRECTORY "${GMAN_COVERAGEALPHA_WORKDIR}")

  add_test(NAME coveragealpha
    COMMAND gman_coveragealpha $<TARGET_FILE:gman_cli>
                               "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_COVERAGEALPHA_WORKDIR}")
  set_tests_properties(coveragealpha PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# A curved sheet of triangles renders with no transparent pixel under each tracer. See tests/watertightsheet_test.cpp.
add_executable(gman_watertightsheet watertightsheet_test.cpp)
target_link_libraries(gman_watertightsheet PRIVATE gman TIFF::TIFF)
add_dependencies(gman_watertightsheet gman_matte)

if(GMAN_BUILD_RAYTRACER)
  add_dependencies(gman_watertightsheet gman_raytracer)

  set(GMAN_WATERTIGHTSHEET_RAYTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/watertightsheet-raytracer-run")
  file(MAKE_DIRECTORY "${GMAN_WATERTIGHTSHEET_RAYTRACER_WORKDIR}")

  add_test(NAME watertightsheet_raytracer
    COMMAND gman_watertightsheet $<TARGET_FILE:gman_cli>
                                 "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                                 gmanraytracer
    WORKING_DIRECTORY "${GMAN_WATERTIGHTSHEET_RAYTRACER_WORKDIR}")
  set_tests_properties(watertightsheet_raytracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

if(GMAN_BUILD_PATHTRACER)
  add_dependencies(gman_watertightsheet gman_pathtracer)

  set(GMAN_WATERTIGHTSHEET_PATHTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/watertightsheet-pathtracer-run")
  file(MAKE_DIRECTORY "${GMAN_WATERTIGHTSHEET_PATHTRACER_WORKDIR}")

  add_test(NAME watertightsheet_pathtracer
    COMMAND gman_watertightsheet $<TARGET_FILE:gman_cli>
                                 "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                                 gmanpathtracer
    WORKING_DIRECTORY "${GMAN_WATERTIGHTSHEET_PATHTRACER_WORKDIR}")
  set_tests_properties(watertightsheet_pathtracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# A light behind the ceiling lights no pixel of the edge where a wall meets it:
# the ray tracer's gather rays, and the path tracer's shadow rays and bounces.
# See tests/walledgerender_test.cpp.
add_executable(gman_walledgerender walledgerender_test.cpp)
target_link_libraries(gman_walledgerender PRIVATE gman TIFF::TIFF)
add_dependencies(gman_walledgerender gman_matte gman_translucent)

if(GMAN_BUILD_RAYTRACER)
  add_dependencies(gman_walledgerender gman_raytracer)

  set(GMAN_WALLEDGE_SHEET_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/walledge-sheet-run")
  file(MAKE_DIRECTORY "${GMAN_WALLEDGE_SHEET_WORKDIR}")

  add_test(NAME walledge_sheet
    COMMAND gman_walledgerender $<TARGET_FILE:gman_cli>
                                "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                                walledge_sheet gmanraytracer
    WORKING_DIRECTORY "${GMAN_WALLEDGE_SHEET_WORKDIR}")
  set_tests_properties(walledge_sheet PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

if(GMAN_BUILD_PATHTRACER)
  add_dependencies(gman_walledgerender gman_pathtracer)

  set(GMAN_WALLEDGE_LAMP_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/walledge-lamp-run")
  file(MAKE_DIRECTORY "${GMAN_WALLEDGE_LAMP_WORKDIR}")

  add_test(NAME walledge_lamp
    COMMAND gman_walledgerender $<TARGET_FILE:gman_cli>
                                "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                                walledge_lamp gmanpathtracer
    WORKING_DIRECTORY "${GMAN_WALLEDGE_LAMP_WORKDIR}")
  set_tests_properties(walledge_lamp PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# Under the path tracer a large see-through lamp lights a floor as the same
# lamp made opaque does. See tests/lampopacity_test.cpp.
if(GMAN_BUILD_PATHTRACER)
  add_executable(gman_lampopacity lampopacity_test.cpp)
  target_link_libraries(gman_lampopacity PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_lampopacity gman_matte gman_pathtracer)

  set(GMAN_LAMPOPACITY_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/lampopacity-run")
  file(MAKE_DIRECTORY "${GMAN_LAMPOPACITY_WORKDIR}")

  add_test(NAME lampopacity
    COMMAND gman_lampopacity $<TARGET_FILE:gman_cli>
                             "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_LAMPOPACITY_WORKDIR}")
  set_tests_properties(lampopacity PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# A Surface naming a module that will not load -- missing entirely, opening
# but exporting no shader, exporting a shader that is not a surface, or
# missing GMANDestroyShader -- reports RIE_NOSHADER at RIE_ERROR, which
# stops the file: exit 1, no image, the report naming the failing Surface.
# A control scene without the bad Surface proves the renderer itself still
# works. See unknownsurface_test.cpp's own comment. Both renderers write
# the same TIFF names, so each gets its own WORKING_DIRECTORY.
add_executable(gman_unknownsurface unknownsurface_test.cpp)
target_link_libraries(gman_unknownsurface PRIVATE gman TIFF::TIFF)
add_dependencies(gman_unknownsurface gman_zbuffer gman_matte gman_plastic gman_notasurface gman_nodestroyshader)

set(GMAN_UNKNOWNSURFACE_ZBUFFER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/unknownsurface-zbuffer-run")
file(MAKE_DIRECTORY "${GMAN_UNKNOWNSURFACE_ZBUFFER_WORKDIR}")

add_test(NAME unknownsurface_zbuffer
  COMMAND gman_unknownsurface $<TARGET_FILE:gman_cli>
                              "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                              gmanzbuffer
  WORKING_DIRECTORY "${GMAN_UNKNOWNSURFACE_ZBUFFER_WORKDIR}")
set_tests_properties(unknownsurface_zbuffer PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

if(GMAN_BUILD_RAYTRACER)
  add_dependencies(gman_unknownsurface gman_raytracer)

  set(GMAN_UNKNOWNSURFACE_RAYTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/unknownsurface-raytracer-run")
  file(MAKE_DIRECTORY "${GMAN_UNKNOWNSURFACE_RAYTRACER_WORKDIR}")

  add_test(NAME unknownsurface_raytracer
    COMMAND gman_unknownsurface $<TARGET_FILE:gman_cli>
                                "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                                gmanraytracer
    WORKING_DIRECTORY "${GMAN_UNKNOWNSURFACE_RAYTRACER_WORKDIR}")
  set_tests_properties(unknownsurface_raytracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# A RIB Atmosphere, Displacement or Imager reaches the renderer as the C
# API's call does: a missing shader stops the file with RIE_NOSHADER, a
# loadable one renders the control scene's pixels. See
# ribshaderrequests_test.cpp's own comment. Both renderers write the same
# TIFF names, so each gets its own WORKING_DIRECTORY.
add_executable(gman_ribshaderrequests ribshaderrequests_test.cpp)
target_link_libraries(gman_ribshaderrequests PRIVATE gman TIFF::TIFF)
add_dependencies(gman_ribshaderrequests gman_zbuffer gman_countingvolume gman_identitydisplacement
  gman_countingimager)

set(GMAN_RIBSHADERREQUESTS_ZBUFFER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/ribshaderrequests-zbuffer-run")
file(MAKE_DIRECTORY "${GMAN_RIBSHADERREQUESTS_ZBUFFER_WORKDIR}")

add_test(NAME ribshaderrequests_zbuffer
  COMMAND gman_ribshaderrequests $<TARGET_FILE:gman_cli>
                                 "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                                 gmanzbuffer
  WORKING_DIRECTORY "${GMAN_RIBSHADERREQUESTS_ZBUFFER_WORKDIR}")
set_tests_properties(ribshaderrequests_zbuffer PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

if(GMAN_BUILD_RAYTRACER)
  add_dependencies(gman_ribshaderrequests gman_raytracer)

  set(GMAN_RIBSHADERREQUESTS_RAYTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/ribshaderrequests-raytracer-run")
  file(MAKE_DIRECTORY "${GMAN_RIBSHADERREQUESTS_RAYTRACER_WORKDIR}")

  add_test(NAME ribshaderrequests_raytracer
    COMMAND gman_ribshaderrequests $<TARGET_FILE:gman_cli>
                                   "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                                   gmanraytracer
    WORKING_DIRECTORY "${GMAN_RIBSHADERREQUESTS_RAYTRACER_WORKDIR}")
  set_tests_properties(ribshaderrequests_raytracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# gman's own error handler prints every report exactly as RiErrorPrint
# does, then stops the file at RIE_ERROR or above: exit 1, no image, the
# next file on the command line still runs. See reportederror_test.cpp's
# own comment.
add_executable(gman_reportederror reportederror_test.cpp)
target_link_libraries(gman_reportederror PRIVATE gman TIFF::TIFF)
add_dependencies(gman_reportederror gman_zbuffer gman_matte)

set(GMAN_REPORTEDERROR_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/reportederror-run")
file(MAKE_DIRECTORY "${GMAN_REPORTEDERROR_WORKDIR}")

add_test(NAME reportederror
  COMMAND gman_reportederror $<TARGET_FILE:gman_cli>
                             "${CMAKE_CURRENT_SOURCE_DIR}/rib"
  WORKING_DIRECTORY "${GMAN_REPORTEDERROR_WORKDIR}")
set_tests_properties(reportederror PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# GMANOutput::save's own pipeline -- gain and gamma on colour, then every
# channel rounded and dithered by RISpec's Quantize rule and clamped into
# the request's range -- and what gman::OutputPNM, gman::OutputTIFF and
# gman::OutputPNG do with the integer samples save hands their writeImage.
# Direct test against those classes, no gman binary, in the test's own working
# directory. The PNG checks compile and link only under GMAN_WITH_PNG.
add_executable(gman_outputnarrowing outputnarrowing_test.cpp)
target_link_libraries(gman_outputnarrowing PRIVATE gman TIFF::TIFF gman_internal_headers)
if(GMAN_WITH_PNG)
  target_compile_definitions(gman_outputnarrowing PRIVATE GMAN_WITH_PNG)
  target_link_libraries(gman_outputnarrowing PRIVATE PNG::PNG)
endif()

set(GMAN_OUTPUTNARROWING_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/outputnarrowing-run")
file(MAKE_DIRECTORY "${GMAN_OUTPUTNARROWING_WORKDIR}")

add_test(NAME outputnarrowing
  COMMAND gman_outputnarrowing
  WORKING_DIRECTORY "${GMAN_OUTPUTNARROWING_WORKDIR}")
set_tests_properties(outputnarrowing PROPERTIES
  LABELS integration)

# tests/goldenimage.h's comparison of two images held in memory: what it counts
# for a float and for an 8-bit golden, and the pairs of sample types it refuses.
add_executable(gman_goldencompare goldencompare_test.cpp)
target_link_libraries(gman_goldencompare PRIVATE TIFF::TIFF)

add_test(NAME goldencompare COMMAND gman_goldencompare)
set_tests_properties(goldencompare PROPERTIES
  LABELS unit)

# gman::quantizedBitsPerSample is 8 for a Quantize max of 255 or below and 16
# above it. Direct unit test against the header function, no gman binary.
add_executable(gman_quantizedbits quantizedbits_test.cpp)
target_link_libraries(gman_quantizedbits PRIVATE gman gman_internal_headers)

add_test(NAME quantizedbits COMMAND gman_quantizedbits)
set_tests_properties(quantizedbits PROPERTIES
  LABELS unit)

# gman::OutputPNG's own DisplayMode contract: "rgb" writes three samples
# with no alpha, "rgba" keeps four with coverage in the fourth, "a" writes
# the coverage byte alone, "z", "az" and "rgbaz" stop with RIE_UNIMPLEMENT
# and no file, and every mode but "rgb" writes straight alpha. Direct test
# against gman::OutputPNG, no gman binary, in the test's own working
# directory. Compiles and links only under GMAN_WITH_PNG.
add_executable(gman_pngdisplaymode pngdisplaymode_test.cpp)
target_link_libraries(gman_pngdisplaymode PRIVATE gman gman_internal_headers)
if(GMAN_WITH_PNG)
  target_compile_definitions(gman_pngdisplaymode PRIVATE GMAN_WITH_PNG)
  target_link_libraries(gman_pngdisplaymode PRIVATE PNG::PNG)
endif()

set(GMAN_PNGDISPLAYMODE_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/pngdisplaymode-run")
file(MAKE_DIRECTORY "${GMAN_PNGDISPLAYMODE_WORKDIR}")

add_test(NAME pngdisplaymode
  COMMAND gman_pngdisplaymode
  WORKING_DIRECTORY "${GMAN_PNGDISPLAYMODE_WORKDIR}")
set_tests_properties(pngdisplaymode PROPERTIES
  LABELS integration)

# gman::OutputPNM and gman::OutputPNG write 16-bit samples, most significant
# byte first, when Quantize's max exceeds 255 and 8-bit samples otherwise,
# and a max above 65535 stops the file. Direct test against those classes, no
# gman binary, in the test's own working directory. The PNG checks compile and
# link only under GMAN_WITH_PNG.
add_executable(gman_output16 output16_test.cpp)
target_link_libraries(gman_output16 PRIVATE gman gman_internal_headers)
if(GMAN_WITH_PNG)
  target_compile_definitions(gman_output16 PRIVATE GMAN_WITH_PNG)
  target_link_libraries(gman_output16 PRIVATE PNG::PNG)
endif()

set(GMAN_OUTPUT16_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/output16-run")
file(MAKE_DIRECTORY "${GMAN_OUTPUT16_WORKDIR}")

add_test(NAME output16
  COMMAND gman_output16
  WORKING_DIRECTORY "${GMAN_OUTPUT16_WORKDIR}")
set_tests_properties(output16 PROPERTIES
  LABELS integration)

# gman::OutputPNG writes no gAMA chunk at any Exposure gamma, so every
# viewer displays its bytes as written.
add_executable(gman_pnggamma pnggamma_test.cpp)
target_link_libraries(gman_pnggamma PRIVATE gman gman_internal_headers)
if(GMAN_WITH_PNG)
  target_compile_definitions(gman_pnggamma PRIVATE GMAN_WITH_PNG)
  target_link_libraries(gman_pnggamma PRIVATE PNG::PNG)
endif()

set(GMAN_PNGGAMMA_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/pnggamma-run")
file(MAKE_DIRECTORY "${GMAN_PNGGAMMA_WORKDIR}")

add_test(NAME pnggamma
  COMMAND gman_pnggamma
  WORKING_DIRECTORY "${GMAN_PNGGAMMA_WORKDIR}")
set_tests_properties(pnggamma PROPERTIES
  LABELS integration)

# gman::sampleHash, gman::unitFloat, gman::sample1D and gman::sample2D: a
# counter-based sampler that is a pure function of its arguments, so call
# order leaves every draw unchanged. The schedule independence check
# drives gman::parallelFor directly.
add_executable(gman_sampler sampler_test.cpp)
target_link_libraries(gman_sampler PRIVATE gman)

add_test(NAME sampler COMMAND gman_sampler)
set_tests_properties(sampler PROPERTIES
  LABELS unit)

# gman's direction warps, their pdfs and the tangent frame. Domain
# checks are driven by gman::sample2D; the statistics draw i.i.d.
# samples so their standard error is the real one.
add_executable(gman_samplewarp samplewarp_test.cpp)
target_link_libraries(gman_samplewarp PRIVATE gman)

add_test(NAME samplewarp COMMAND gman_samplewarp)
set_tests_properties(samplewarp PROPERTIES
  LABELS unit)

# gman::BSDF and its Lambert lobe: energy, reciprocity, sidedness, sample
# against pdf by histogram, clamping, capacity and no heap allocation.
# The statistics draw i.i.d. samples, as samplewarp's do. Links
# raybvhallocator.cpp for its counting operator new.
add_executable(gman_bsdf bsdf_test.cpp raybvhallocator.cpp)
target_link_libraries(gman_bsdf PRIVATE gman)

add_test(NAME bsdf COMMAND gman_bsdf)
set_tests_properties(bsdf PROPERTIES
  LABELS unit)

# gman::BSDF's diffuse transmission lobe: the five LobeKind values, f and pdf
# on the side opposite wo, a wo below the normal, the weight clamp, the lobe
# limit, a histogram of sample against pdf, tauD summing the transmission
# weights alone and the white-furnace energy of a closure that pairs it with a
# Lambert lobe. See tests/diffusetransmission_test.cpp.
add_executable(gman_diffusetransmission diffusetransmission_test.cpp)
target_link_libraries(gman_diffusetransmission PRIVATE gman)

add_test(NAME diffusetransmission COMMAND gman_diffusetransmission)
set_tests_properties(diffusetransmission PROPERTIES
  LABELS unit)

# gman::BSDF's GGX lobe: a double-precision reference, reciprocity,
# sidedness, the eval underflow guard, clamping, capacity and no heap
# allocation. Links raybvhallocator.cpp as bsdf's own test does.
add_executable(gman_bsdfggx bsdfggx_test.cpp raybvhallocator.cpp)
target_link_libraries(gman_bsdfggx PRIVATE gman)

add_test(NAME bsdfggx COMMAND gman_bsdfggx)
set_tests_properties(bsdfggx PROPERTIES
  LABELS unit)

# gman::BSDF's GGX lobe's statistics: energy by quadrature and by a view's sample,
# sample against pdf by histogram, and a two-lobe mixture.
add_executable(gman_bsdfggxstats bsdfggxstats_test.cpp)
target_link_libraries(gman_bsdfggxstats PRIVATE gman)

add_test(NAME bsdfggxstats COMMAND gman_bsdfggxstats)
set_tests_properties(bsdfggxstats PROPERTIES
  LABELS unit)

# gman::BSDF's coat lobe: f as the dielectric Fresnel reflectance at the half vector times a unit
# GGX lobe, its reciprocity, the 1 - tint * F scaling at the view of the lobes beneath it and no
# lobe above it, the directional albedo at most 1.001, a view's sample against its eval and pdf,
# the clamps and the lobe limit, the summaries without the coat and the draws of a black coat
# against a black GGX lobe. See tests/bsdfcoat_test.cpp.
add_executable(gman_bsdfcoat bsdfcoat_test.cpp)
target_link_libraries(gman_bsdfcoat PRIVATE gman)

add_test(NAME bsdfcoat COMMAND gman_bsdfcoat)
set_tests_properties(bsdfcoat PROPERTIES
  LABELS unit)

# gman::BSDFBuilder against the contract gmanbsdf.h states: build() holds one lobe per adder call,
# over in-range arguments and every clamped one, at the normalized shading normal; an adder past
# kMaxLobes throws RIE_LIMIT and leaves the builder as it was; a reused builder leaves the closure
# it built unchanged; and gman::BSDF takes no lobe of its own. See tests/bsdfbuilder_test.cpp.
add_executable(gman_bsdfbuilder bsdfbuilder_test.cpp)
target_link_libraries(gman_bsdfbuilder PRIVATE gman)

add_test(NAME bsdfbuilder COMMAND gman_bsdfbuilder)
set_tests_properties(bsdfbuilder PROPERTIES
  LABELS unit)

# gman::BSDF's base normal and gman::BSDFView: BSDFBuilder::build() sets the base normal to the
# shading normal, withBaseNormal stores its argument bit for bit and leaves its source unchanged,
# and gman::bsdf stamps the hit's N on a null shader's closure and on a shader's. A view's eval and
# sample weight are those of the closure restamped with its own shading normal times bumpShadowing,
# and its pdf, wi, isDelta, lobeIndex and failures are that closure's; its eval is a closed-form f
# times |n_s . wi| where no base normal is stamped; its weight groups (f * bumpShadowing) * (|n_s .
# wi| / pdf) as the path tracer groups it, delta draws included; and its etaScale is eta^2 entering,
# 1 / eta^2 leaving and 1 otherwise, judged against the base normal. A BSDF with no dielectric draws
# bit for bit as one of the same lobes and base normal built on the opposite shading normal. A
# non-delta draw stands only on its lobe's side of the shading normal. See tests/bsdfview_test.cpp.
add_executable(gman_bsdfview bsdfview_test.cpp)
target_link_libraries(gman_bsdfview PRIVATE gman)

add_test(NAME bsdfview COMMAND gman_bsdfview)
set_tests_properties(bsdfview PROPERTIES
  LABELS unit)

# gman::BSDF's mirror and dielectric delta lobes: a double-precision
# reference for exact Fresnel, reflection and Snell refraction; direction,
# Fresnel, energy and reciprocity; a three-lobe mixture; clamping, eta
# bounds, capacity and failed draws; shadowTransmittance; and no heap
# allocation. Links raybvhallocator.cpp as bsdf's own test does.
add_executable(gman_bsdfdelta bsdfdelta_test.cpp raybvhallocator.cpp)
target_link_libraries(gman_bsdfdelta PRIVATE gman)

add_test(NAME bsdfdelta COMMAND gman_bsdfdelta)
set_tests_properties(bsdfdelta PROPERTIES
  LABELS unit)

# GMANObject's API through the raster factory: each parent's append returns
# the child it stored, and every corner of every face is a vertex of its
# object. Loads the default shader. See tests/rasterowners_test.cpp.
add_executable(gman_rasterowners rasterowners_test.cpp)
target_link_libraries(gman_rasterowners PRIVATE gman gman_raster gman_internal_headers)

add_test(NAME rasterowners COMMAND gman_rasterowners)
set_tests_properties(rasterowners PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

set(counting_allocator_tests
  gman_raybvhalloc gman_bsdf gman_bsdfggx gman_bsdfdelta)

# Each executable that replaces the global operator new exports it, so the
# libraries it links bind the replacement under link-time optimization on
# Mach-O; ELF exports it already.
foreach(counting_allocator_test IN LISTS counting_allocator_tests)
  target_link_options(${counting_allocator_test} PRIVATE
    "$<$<PLATFORM_ID:Darwin>:LINKER:-export_dynamic>")
endforeach()

# A Windows DLL allocates through a C runtime that differs from the test
# executable's. The replacement operator new of these tests is not called for
# the library's allocations there. The tests skip their counting checks and run
# every other check.
if(WIN32)
  foreach(counting_allocator_test IN LISTS counting_allocator_tests)
    target_compile_definitions(${counting_allocator_test} PRIVATE
      GMAN_ALLOCATOR_NOT_SHARED)
  endforeach()
endif()

# gman::bsdf, the shading API's free function: plastic matches a hand-built
# env, matte builds at the shading normal, a null shader answers Cs as one
# Lambert lobe, and glass answers its dielectric lobe. Shaders load through
# GMANAttributes::setSurface, as shaderbsdf_test.cpp's do. Links no path
# tracer code; the include path alone lets pathtracerscene.h's shared
# helpers, unused here, still compile.
add_executable(gman_hitbsdf hitbsdf_test.cpp)
target_link_libraries(gman_hitbsdf PRIVATE gman gman_ray gman_internal_headers)
target_include_directories(gman_hitbsdf PRIVATE
  $<TARGET_PROPERTY:gman_pathtracer_objects,INTERFACE_INCLUDE_DIRECTORIES>)
add_dependencies(gman_hitbsdf gman_matte gman_plastic gman_glass)

add_test(NAME hitbsdf COMMAND gman_hitbsdf)
set_tests_properties(hitbsdf PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# Each of the eight surface shaders that override bsdf defines its BSDF, and
# gman::shadeWithBSDF returns gman::shade's Ci and Oi under the ambient and
# dome lights alone, gman::bsdf's answer and shade's ray calls. The test writes
# the maps that paintedplastic and shinymetal read into its own directory. See
# tests/shadewithbsdfshaders_test.cpp.
add_executable(gman_shadewithbsdfshaders shadewithbsdfshaders_test.cpp)
target_link_libraries(gman_shadewithbsdfshaders PRIVATE gman gman_ray gman_internal_headers TIFF::TIFF)
target_include_directories(gman_shadewithbsdfshaders PRIVATE
  $<TARGET_PROPERTY:gman_pathtracer_objects,INTERFACE_INCLUDE_DIRECTORIES>)
add_dependencies(gman_shadewithbsdfshaders gman_glass gman_matte gman_metal gman_mirror gman_paintedplastic gman_plastic
  gman_shinymetal gman_translucent)

set(GMAN_SHADEWITHBSDFSHADERS_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/shadewithbsdfshaders-run")
file(MAKE_DIRECTORY "${GMAN_SHADEWITHBSDFSHADERS_WORKDIR}")

add_test(NAME shadewithbsdfshaders COMMAND gman_shadewithbsdfshaders
  WORKING_DIRECTORY "${GMAN_SHADEWITHBSDFSHADERS_WORKDIR}")
set_tests_properties(shadewithbsdfshaders PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# RiOptionV's handling of Option "pathtracer" "integer samples": unset reads 4,
# a later Option replaces an earlier one, a value below 1 leaves it
# unchanged but logs a warning, and an unrelated token or Option name --
# "render" "string indirect" and "radiosity" "float elementsize" included --
# changes nothing. See tests/pathtraceroption_test.cpp.
add_executable(gman_pathtraceroption pathtraceroption_test.cpp)
target_link_libraries(gman_pathtraceroption PRIVATE gman gman_internal_headers)

add_test(NAME pathtraceroption COMMAND gman_pathtraceroption)
set_tests_properties(pathtraceroption PROPERTIES
  LABELS integration)

# The option store: RiOptionV keeps every Option parameter the typed
# handlers do not read, readable by Option name and parameter identifier.
# Each storage type round-trips, a later value replaces and another
# parameter accumulates, values are owned, the three pairs the typed
# handlers read stay out, an unresolvable token drops silently, and a
# frame's Options end with it. See tests/optionstore_test.cpp.
add_executable(gman_optionstore optionstore_test.cpp)
target_link_libraries(gman_optionstore PRIVATE gman gman_internal_headers)

add_test(NAME optionstore COMMAND gman_optionstore)
set_tests_properties(optionstore PROPERTIES
  LABELS unit)

# The sphere furnace: a point light at the centre of a closed diffuse
# sphere converges to rho * I / (R^2 * (1 - rho)), and the estimate's
# standard deviation falls as more paths average per slot. Linked against
# gman_pathtracer_objects, which still compiles GMANPathtraceRenderer
# itself. See tests/pathtracerfurnace_test.cpp.
add_executable(gman_pathtracerfurnace pathtracerfurnace_test.cpp)
target_link_libraries(gman_pathtracerfurnace PRIVATE gman gman_internal_headers gman_pathtracer_objects)
add_dependencies(gman_pathtracerfurnace gman_matte)

add_test(NAME pathtracerfurnace COMMAND gman_pathtracerfurnace)
set_tests_properties(pathtracerfurnace PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# Next-event estimation on the floor scene, one light at a time: a point,
# a spot and a distant light each match rho * Cl(p) * cos(theta). Linked
# against gman_pathtracer_objects, which still compiles
# GMANPathtraceRenderer itself. See tests/pathtracerdirect_test.cpp.
add_executable(gman_pathtracerdirect pathtracerdirect_test.cpp)
target_link_libraries(gman_pathtracerdirect PRIVATE gman gman_internal_headers gman_pathtracer_objects)
add_dependencies(gman_pathtracerdirect gman_matte)

add_test(NAME pathtracerdirect COMMAND gman_pathtracerdirect)
set_tests_properties(pathtracerdirect PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# Next-event estimation on the floor scene: two point lights sum their own
# terms, checked by pathtracerdirectsum_statistical; the removed Option
# "pathtracer" "string ambient" leaves a floor under an ambientlight reading
# Ka * Cs * L, and a floor under no ambient light renders as under a dark
# ambientlight while a lit one adds Ka * Cs * L, checked by
# pathtracerdirectsum. Linked against gman_pathtracer_objects, which still
# compiles GMANPathtraceRenderer itself.
# See tests/pathtracerdirectsum_test.cpp.
add_executable(gman_pathtracerdirectsum pathtracerdirectsum_test.cpp)
target_link_libraries(gman_pathtracerdirectsum PRIVATE gman gman_internal_headers gman_pathtracer_objects)
add_dependencies(gman_pathtracerdirectsum gman_matte)

add_test(NAME pathtracerdirectsum COMMAND gman_pathtracerdirectsum)
set_tests_properties(pathtracerdirectsum PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

add_test(NAME pathtracerdirectsum_statistical COMMAND gman_pathtracerdirectsum --statistical)
set_tests_properties(pathtracerdirectsum_statistical PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# A shinymetal sphere with an environment map, lit by an ambientlight alone:
# the path tracer reads Os * Cs * Ka * L, the shader's ambient term with the
# environment term cancelled, while the ray tracer reads it with the
# environment added. See tests/pathtracerambientterm_test.cpp.
add_executable(gman_pathtracerambientterm pathtracerambientterm_test.cpp)
target_link_libraries(gman_pathtracerambientterm PRIVATE gman gman_internal_headers
  gman_raytracer_objects gman_pathtracer_objects TIFF::TIFF)
add_dependencies(gman_pathtracerambientterm gman_shinymetal)

add_test(NAME pathtracerambientterm COMMAND gman_pathtracerambientterm)
set_tests_properties(pathtracerambientterm PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# The path tracer's own shadow walk: a two-face glass pane passes
# (1 - F)^2, a half-opaque matte blocker passes 1 - Os, an opaque blocker
# passes nothing, and a smooth floor under a grazing light starts its walk
# from the lifted origin. Linked against gman_pathtracer_objects, which still
# compiles GMANPathtraceRenderer itself. See tests/pathtracershadow_test.cpp.
add_executable(gman_pathtracershadow pathtracershadow_test.cpp)
target_link_libraries(gman_pathtracershadow PRIVATE gman gman_internal_headers gman_pathtracer_objects)
add_dependencies(gman_pathtracershadow gman_matte gman_glass)

add_test(NAME pathtracershadow COMMAND gman_pathtracershadow)
set_tests_properties(pathtracershadow PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# The shadow walk's own composite-layer cap, built twice from the same
# source at PATHTRACER_SHADOW_CAP_COUNT 0 and 1, each an offset from
# gman::kMaxCompositeLayers: at the cap, zero-opacity blockers stacked 0.1
# apart still pass light, and one more -- past gman::kMaxCompositeLayers --
# reads opaque. See tests/pathtracershadowcap_test.cpp.
add_executable(gman_pathtracershadowcap16 pathtracershadowcap_test.cpp)
target_compile_definitions(gman_pathtracershadowcap16 PRIVATE PATHTRACER_SHADOW_CAP_COUNT=0)
target_link_libraries(gman_pathtracershadowcap16 PRIVATE gman gman_internal_headers gman_pathtracer_objects)
add_dependencies(gman_pathtracershadowcap16 gman_matte)

add_test(NAME pathtracershadowcap16 COMMAND gman_pathtracershadowcap16)
set_tests_properties(pathtracershadowcap16 PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

add_executable(gman_pathtracershadowcap17 pathtracershadowcap_test.cpp)
target_compile_definitions(gman_pathtracershadowcap17 PRIVATE PATHTRACER_SHADOW_CAP_COUNT=1)
target_link_libraries(gman_pathtracershadowcap17 PRIVATE gman gman_internal_headers gman_pathtracer_objects)
add_dependencies(gman_pathtracershadowcap17 gman_matte)

add_test(NAME pathtracershadowcap17 COMMAND gman_pathtracershadowcap17)
set_tests_properties(pathtracershadowcap17 PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# The sample buffer's own frame-level invariants: escape to background,
# the environment term under no light, coverage weighting colour and
# alpha, depth, antialiasing, a repeat and a crop matching bit for bit, an
# unresolvable indirect pass changing nothing but the log, and a
# non-finite escape dropping its own path. Linked against
# gman_pathtracer_objects, which still compiles GMANPathtraceRenderer
# itself. See tests/pathtracerframe_test.cpp.
add_executable(gman_pathtracerframe pathtracerframe_test.cpp)
target_link_libraries(gman_pathtracerframe PRIVATE gman gman_internal_headers gman_pathtracer_objects)
add_dependencies(gman_pathtracerframe gman_matte)

add_test(NAME pathtracerframe COMMAND gman_pathtracerframe)
set_tests_properties(pathtracerframe PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# `gman -r gmanpathtracer` renders tests/rib/pathtracer_samples.rib to a
# non-black centre pixel and a black corner, and a second render writes the
# same pixels. Registered only when the plugin builds, since
# `-r gmanpathtracer` has nothing to load otherwise.
if(GMAN_BUILD_PATHTRACER)
  add_executable(gman_pathtracerrender pathtracerrender_test.cpp)
  target_link_libraries(gman_pathtracerrender PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_pathtracerrender gman_pathtracer)

  set(GMAN_PATHTRACERRENDER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/pathtracerrender-run")
  file(MAKE_DIRECTORY "${GMAN_PATHTRACERRENDER_WORKDIR}")

  add_test(NAME pathtracerrender
    COMMAND gman_pathtracerrender $<TARGET_FILE:gman_cli>
                                  "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_PATHTRACERRENDER_WORKDIR}")
  set_tests_properties(pathtracerrender PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# `gman -r gmanpathtracer` weights light and BSDF samples by a mapped card's bent normal.
if(GMAN_BUILD_PATHTRACER)
  add_executable(gman_normalmappathtracer normalmappathtracer_test.cpp)
  target_link_libraries(gman_normalmappathtracer PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_normalmappathtracer gman_pathtracer gman_paintedplastic)

  set(GMAN_NORMALMAPPATHTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/normalmappathtracer-run")
  file(MAKE_DIRECTORY "${GMAN_NORMALMAPPATHTRACER_WORKDIR}")

  add_test(NAME normalmappathtracer
    COMMAND gman_normalmappathtracer $<TARGET_FILE:gman_cli>
                                     "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_NORMALMAPPATHTRACER_WORKDIR}")
  set_tests_properties(normalmappathtracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# AreaLightSource parses through GMANRIBParse and builds a GMAN_LIGHT_AREA
# light; GMANAttributes' own pending area light scopes through
# Illuminate/AttributeBegin/AttributeEnd like the light list already does.
# Drives GMANRIBParse and GMANRenderManImpl directly, in process, following
# tests/pointscount_test.cpp's own technique, hence the same
# LD_LIBRARY_PATH/DYLD_LIBRARY_PATH as tests/basicstate.c. See
# tests/arealightsource_test.cpp.
add_executable(gman_arealightsource arealightsource_test.cpp)
target_link_libraries(gman_arealightsource PRIVATE gman gman_internal_headers)

add_test(NAME arealightsource
  COMMAND gman_arealightsource "${CMAKE_CURRENT_SOURCE_DIR}/rib")
set_tests_properties(arealightsource PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# The counts-aware RiPolygonV rejects a negative or overflowing nverts,
# with or without a "P" parameter, warning once and adding nothing to the
# world rather than throwing or dropping the request silently. Drives
# GMANRenderManImpl directly, in process, the same technique and
# LD_LIBRARY_PATH/DYLD_LIBRARY_PATH as tests/arealightsource_test.cpp. See
# tests/polygonnverts_test.cpp.
add_executable(gman_polygonnverts polygonnverts_test.cpp)
target_link_libraries(gman_polygonnverts PRIVATE gman gman_internal_headers)

add_test(NAME polygonnverts COMMAND gman_polygonnverts)
set_tests_properties(polygonnverts PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# A world owns the primitives it is given: a GMANWorld destroys
# each one with itself, and an empty gman::Owned adds nothing. Each factory
# returns an empty owner for a mesh with no face, and a failed request adds
# nothing to the world, which an in-process ray-traced render with a radiosity
# pass shows by skipping no primitive. A NuPatch the ray factory drops warns
# once per world. See tests/primitiveowners_test.cpp.
add_executable(gman_primitiveowners primitiveowners_test.cpp)
target_link_libraries(gman_primitiveowners PRIVATE gman gman_ray gman_raster gman_internal_headers)

add_test(NAME primitiveowners COMMAND gman_primitiveowners)
set_tests_properties(primitiveowners PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

add_executable(gman_world world_test.cpp)
target_link_libraries(gman_world PRIVATE gman gman_internal_headers)

add_test(NAME world COMMAND gman_world)
set_tests_properties(world PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

add_executable(gman_clone clone_test.cpp)
target_link_libraries(gman_clone PRIVATE gman gman_ray gman_raster gman_internal_headers)

add_test(NAME clone COMMAND gman_clone)
set_tests_properties(clone PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

gman_add_plugin(gman_worldprobe worldprobe_renderer_plugin.cpp)
target_link_libraries(gman_worldprobe PRIVATE gman gman_ray)
set_target_properties(gman_worldprobe PROPERTIES OUTPUT_NAME "worldprobe")

add_executable(gman_worldlifecycle worldlifecycle_test.cpp)
target_link_libraries(gman_worldlifecycle PRIVATE gman gman_internal_headers)
add_dependencies(gman_worldlifecycle gman_worldprobe)

add_test(NAME worldlifecycle COMMAND gman_worldlifecycle)
set_tests_properties(worldlifecycle PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# A clone of a clone renders the image its scene renders: the clonerender
# plugin renders a world's clone's clone through the renderer
# GMAN_CLONE_RENDERER names, and each fixture's TIFF equals the direct
# render's byte for byte. See tests/clonerender_test.cpp.
gman_add_plugin(gman_clonerender clonerender_renderer_plugin.cpp)
set_target_properties(gman_clonerender PROPERTIES OUTPUT_NAME "clonerender")

add_executable(gman_clonerendercompare clonerender_test.cpp)
target_link_libraries(gman_clonerendercompare PRIVATE gman)
add_dependencies(gman_clonerendercompare gman_clonerender)

set(GMAN_CLONERENDER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/clonerender-run")
file(MAKE_DIRECTORY "${GMAN_CLONERENDER_WORKDIR}")

add_test(NAME clonerender
  COMMAND gman_clonerendercompare $<TARGET_FILE:gman_cli>
                                  "${CMAKE_CURRENT_SOURCE_DIR}/rib"
  WORKING_DIRECTORY "${GMAN_CLONERENDER_WORKDIR}")
set_tests_properties(clonerender PROPERTIES
  ENVIRONMENT "${GMAN_PHASE2_ENV}"
  LABELS integration)

# GMANSphere's and GMANDisk's own uniform-area sampler: a closed-form area,
# an independent finite-difference quadrature of the Jacobian, a
# uniform-by-area histogram, a degenerate primitive and the sampled normal.
# See tests/emitterprimitive_test.cpp.
add_executable(gman_emitterprimitive emitterprimitive_test.cpp)
target_link_libraries(gman_emitterprimitive PRIVATE gman gman_ray)

add_test(NAME emitterprimitive COMMAND gman_emitterprimitive)
set_tests_properties(emitterprimitive PROPERTIES
  LABELS unit)

# gman::emitters/sample/samplePoint over a hand-built world: enumeration,
# power(), sample's delta and area branches and samplePoint's delta branch,
# plus appearanceOf's own exclusion of an illuminated area light from
# Appearance::lights. See tests/emitter_test.cpp.
add_executable(gman_emitter emitter_test.cpp)
target_link_libraries(gman_emitter PRIVATE gman gman_ray)

add_test(NAME emitter COMMAND gman_emitter)
set_tests_properties(emitter PROPERTIES
  LABELS integration)

# A dome light is an infinite emitter. gman::emitters lists a dome light held by
# several primitives once. sample returns a direction uniform over the sphere
# with the radiance unscaled. samplePoint returns no point (pdf 0).
# lightChoiceWeight is pi times the mean radiance at every point. See
# tests/emitterdome_test.cpp.
add_executable(gman_emitterdome emitterdome_test.cpp)
target_link_libraries(gman_emitterdome PRIVATE gman gman_ray)

add_test(NAME emitterdome COMMAND gman_emitterdome)
set_tests_properties(emitterdome PROPERTIES
  LABELS unit)

# gman::sample draws an area emitter uniformly in the solid angle it subtends:
# from hand-built receiving points, the pdf integrates to the share of draws
# accepted, every draw's pdf equals lightSolidAnglePdf at the hit its ray
# meets, and each region of the emitter takes its integral's share of the
# draws. emittersolidangle draws 2^8 times per case and omits the quadrature
# checks, which emittersolidangle_statistical runs at 2^14 draws. See
# tests/emittersolidangle_test.cpp.
add_executable(gman_emittersolidangle emittersolidangle_test.cpp)
target_link_libraries(gman_emittersolidangle PRIVATE gman gman_ray)

add_test(NAME emittersolidangle COMMAND gman_emittersolidangle)
set_tests_properties(emittersolidangle PROPERTIES
  LABELS unit)

add_test(NAME emittersolidangle_statistical COMMAND gman_emittersolidangle --statistical)
set_tests_properties(emittersolidangle_statistical PROPERTIES
  LABELS unit)

# gman::sample and gman::lightSolidAnglePdf keep their accuracy for a tiny
# emitter and a receiver a hair from its plane, and answer zero where the
# receiver sees no solid angle. See tests/emitterprecision_test.cpp.
add_executable(gman_emitterprecision emitterprecision_test.cpp)
target_link_libraries(gman_emitterprecision PRIVATE gman gman_ray)

add_test(NAME emitterprecision COMMAND gman_emitterprecision)
set_tests_properties(emitterprecision PROPERTIES
  LABELS unit)

# The shadowTarget of a gman::sample area draw lies off the surface of its
# emitter: a gman::shadowWalk from a receiving point 5 or 50 from a small disk,
# sphere, hemisphere zone or polygon mesh, or beside a disk 50 away, meets no
# part of the emitter, by area and by solid angle. A sweep of the same shapes
# walks from 0.5 to 1e4, with lengths on both sides of every power of two, in
# three placements: the emitter near the origin, the emitter far from it and
# the receiving point near it. A blocker still shadows: an opaque square 1e-3
# in front of the emitter, and one square of a two-square mesh in front of the
# other. See tests/emittershadowtarget_test.cpp.
add_executable(gman_emittershadowtarget emittershadowtarget_test.cpp)
target_link_libraries(gman_emittershadowtarget PRIVATE gman gman_ray)

add_test(NAME emittershadowtarget COMMAND gman_emittershadowtarget)
set_tests_properties(emittershadowtarget PROPERTIES
  LABELS unit)

# The path tracer's own area-light behaviour, split three ways into one binary
# each: a sphere light over the shared floor scene against its closed-form
# irradiance and a smoke check that droppedPathCount and alpha still hold on
# that render; the same floor on the far side of the sphere's own fixed
# preview point; and emitter-hit accounting covering a direct camera hit, a
# mirror bounce and a glass transmission. Each links against
# gman_pathtracer_objects, which still compiles GMANPathtraceRenderer itself.
# See tests/pathtracerarealight_test.cpp,
# tests/pathtracerarealightfarside_test.cpp and
# tests/pathtracerarealighthit_test.cpp.
add_executable(gman_pathtracerarealight pathtracerarealight_test.cpp)
target_link_libraries(gman_pathtracerarealight PRIVATE gman gman_internal_headers gman_pathtracer_objects)
add_dependencies(gman_pathtracerarealight gman_matte)

add_test(NAME pathtracerarealight COMMAND gman_pathtracerarealight)
set_tests_properties(pathtracerarealight PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

add_executable(gman_pathtracerarealightfarside pathtracerarealightfarside_test.cpp)
target_link_libraries(gman_pathtracerarealightfarside PRIVATE gman gman_internal_headers gman_pathtracer_objects)
add_dependencies(gman_pathtracerarealightfarside gman_matte)

add_test(NAME pathtracerarealightfarside COMMAND gman_pathtracerarealightfarside)
set_tests_properties(pathtracerarealightfarside PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

add_executable(gman_pathtracerarealighthit pathtracerarealighthit_test.cpp)
target_link_libraries(gman_pathtracerarealighthit PRIVATE gman gman_internal_headers gman_pathtracer_objects)
add_dependencies(gman_pathtracerarealighthit gman_mirror gman_glass)

add_test(NAME pathtracerarealighthit COMMAND gman_pathtracerarealighthit)
set_tests_properties(pathtracerarealighthit PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# The sphere-over-floor scene scaled about the eye, small and large, and
# with a translucent pane between the sphere and the floor: proofs that the
# shadow walk's own margin off the emitter tracks the scene's own scale and
# re-aims after a large blocker's own offset. See
# tests/pathtracerarealightscale_test.cpp,
# tests/pathtracerarealightscalelarge_test.cpp and
# tests/pathtracerarealightpane_test.cpp.
add_executable(gman_pathtracerarealightscale pathtracerarealightscale_test.cpp)
target_link_libraries(gman_pathtracerarealightscale PRIVATE gman gman_internal_headers gman_pathtracer_objects)
add_dependencies(gman_pathtracerarealightscale gman_matte)

add_test(NAME pathtracerarealightscale COMMAND gman_pathtracerarealightscale)
set_tests_properties(pathtracerarealightscale PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

add_executable(gman_pathtracerarealightscalelarge pathtracerarealightscalelarge_test.cpp)
target_link_libraries(gman_pathtracerarealightscalelarge PRIVATE gman gman_internal_headers
  gman_pathtracer_objects)
add_dependencies(gman_pathtracerarealightscalelarge gman_matte)

add_test(NAME pathtracerarealightscalelarge COMMAND gman_pathtracerarealightscalelarge)
set_tests_properties(pathtracerarealightscalelarge PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

add_executable(gman_pathtracerarealightpane pathtracerarealightpane_test.cpp)
target_link_libraries(gman_pathtracerarealightpane PRIVATE gman gman_internal_headers gman_pathtracer_objects)
add_dependencies(gman_pathtracerarealightpane gman_matte)

add_test(NAME pathtracerarealightpane COMMAND gman_pathtracerarealightpane)
set_tests_properties(pathtracerarealightpane PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# A path-traced vertex draws its direct light only from the emitters that its
# light list includes, and weights next-event estimation and an emitter hit by
# that one choice. A point light scoped away from the floor does not change the
# floor values under a sphere light, with multiple importance sampling (MIS) on
# and off. A floor whose list holds no light still receives the bounce off a
# lit wall. A path that scatters at the floor and again at a wall under another
# scope gives the same floor values with MIS on and off. Links against both
# renderers' objects, as exposurebounce does. See
# tests/pathtracerlightscope_test.cpp.
add_executable(gman_pathtracerlightscope pathtracerlightscope_test.cpp)
target_link_libraries(gman_pathtracerlightscope PRIVATE gman gman_internal_headers
  gman_raytracer_objects gman_pathtracer_objects)
add_dependencies(gman_pathtracerlightscope gman_matte)

add_test(NAME pathtracerlightscope COMMAND gman_pathtracerlightscope)
set_tests_properties(pathtracerlightscope PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# A polygon panel under the path tracer: the floor under a 2 x 2 panel against
# Lambert's formula for a polygonal luminaire, and a camera ray's direct view
# of panels wound toward and away from it, one with vertex normals that
# disagree with its plane normal. See tests/pathtracerpolygonlight_test.cpp.
add_executable(gman_pathtracerpolygonlight pathtracerpolygonlight_test.cpp)
target_link_libraries(gman_pathtracerpolygonlight PRIVATE gman gman_internal_headers gman_pathtracer_objects)
add_dependencies(gman_pathtracerpolygonlight gman_matte)

add_test(NAME pathtracerpolygonlight COMMAND gman_pathtracerpolygonlight)
set_tests_properties(pathtracerpolygonlight PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# The renderer's own multiple-importance-sampling weight computation,
# called directly rather than through a render: next-event estimation's
# weight, an emitter hit's weight, the light-choice probability the two
# share and the off switch. Linked against gman_pathtracer_objects, which
# still compiles GMANPathtraceRenderer itself, the same reachability
# tests/hitbsdf_test.cpp has into libgman via gman_internal_headers. See
# tests/pathtracermisweight_test.cpp.
add_executable(gman_pathtracermisweight pathtracermisweight_test.cpp)
target_link_libraries(gman_pathtracermisweight PRIVATE gman gman_internal_headers gman_pathtracer_objects)

add_test(NAME pathtracermisweight COMMAND gman_pathtracermisweight)
set_tests_properties(pathtracermisweight PROPERTIES
  LABELS unit)

# The renderer's Russian roulette survival probability, called directly: a
# lossless path's throughput, a gaining path's, a losing path's and the
# vertices before roulette. See tests/pathtracerroulette_test.cpp.
add_executable(gman_pathtracerroulette pathtracerroulette_test.cpp)
target_link_libraries(gman_pathtracerroulette PRIVATE gman gman_internal_headers gman_pathtracer_objects)

add_test(NAME pathtracerroulette COMMAND gman_pathtracerroulette)
set_tests_properties(pathtracerroulette PROPERTIES
  LABELS unit)

# The test evaluates escapeWeight for every eligibility, path state and multiple
# importance sampling (MIS) setting. It checks that escapeWeight and the weight
# of next-event estimation sum to 1. It also checks the probability that a dome
# light has in the light choice beside a distant light, under a scope that
# includes the dome light and under one that excludes it. No frame is rendered.
# See tests/pathtracerdomeweight_test.cpp.
add_executable(gman_pathtracerdomeweight pathtracerdomeweight_test.cpp)
target_link_libraries(gman_pathtracerdomeweight PRIVATE gman gman_internal_headers gman_pathtracer_objects)

add_test(NAME pathtracerdomeweight COMMAND gman_pathtracerdomeweight)
set_tests_properties(pathtracerdomeweight PROPERTIES
  LABELS unit)

# Path-traced pixel values under a dome light. A matte sphere under the open dome
# light has mean rho * L, with multiple importance sampling (MIS) on and off. A
# mirror sphere has Kr * Cs * L when its light list includes the dome light and
# 0 when it excludes it. A camera ray that reflects off two mirror spheres has
# (Kr * Cs)^2 * L when the list of the last sphere includes the dome light and
# 0 when it excludes it. With a clear card filling the view, every pixel is the
# background. Inside a closed shell, every pixel is 0. See
# tests/pathtracerdome_test.cpp.
add_executable(gman_pathtracerdome pathtracerdome_test.cpp)
target_link_libraries(gman_pathtracerdome PRIVATE gman gman_internal_headers
  gman_raytracer_objects gman_pathtracer_objects)
add_dependencies(gman_pathtracerdome gman_matte gman_mirror)

add_test(NAME pathtracerdome COMMAND gman_pathtracerdome)
set_tests_properties(pathtracerdome PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# Path-traced radiance at a floor of reflectance 0.5 under a dome light, with
# multiple importance sampling (MIS) on and off. With the dome light and a
# distant light in the light list of the floor, and a pointlight in the list of
# a clear card, the mean is rho * L from the dome light plus the distant term,
# because the scope of the floor excludes the pointlight, so its probability in
# the light choice is 0. With the distant light alone in the list of the floor
# and the dome light in the list of the card, the mean is the distant term
# alone. Beside a black wall, with the dome light in the list of the floor, the
# mean is rho * L * V in closed form. See tests/pathtracerdomefloor_test.cpp.
add_executable(gman_pathtracerdomefloor pathtracerdomefloor_test.cpp)
target_link_libraries(gman_pathtracerdomefloor PRIVATE gman gman_internal_headers
  gman_raytracer_objects gman_pathtracer_objects)
add_dependencies(gman_pathtracerdomefloor gman_matte)

add_test(NAME pathtracerdomefloor COMMAND gman_pathtracerdomefloor)
set_tests_properties(pathtracerdomefloor PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# Veach's plates: a sharp GGX lobe under a large area light. MIS-on and
# light-only sampling must converge to the same high-sample reference
# mean, and MIS-on's own residual variance must fall well below
# light-only's -- the physically meaningful claim multiple importance
# sampling exists to deliver. See tests/pathtracermisveach_test.cpp.
add_executable(gman_pathtracermisveach pathtracermisveach_test.cpp)
target_link_libraries(gman_pathtracermisveach PRIVATE gman gman_internal_headers gman_pathtracer_objects)

add_test(NAME pathtracermisveach COMMAND gman_pathtracermisveach)
set_tests_properties(pathtracermisveach PROPERTIES
  LABELS integration)

# Two area lights of different power and distance over one floor: the
# floor's own mean sums their analytic irradiance, guarding the one
# mistake no single-light area-light scene here can catch -- the
# light-choice probability read at the wrong vertex. See
# tests/pathtracermistwolight_test.cpp.
add_executable(gman_pathtracermistwolight pathtracermistwolight_test.cpp)
target_link_libraries(gman_pathtracermistwolight PRIVATE gman gman_internal_headers gman_pathtracer_objects)
add_dependencies(gman_pathtracermistwolight gman_matte)

add_test(NAME pathtracermistwolight COMMAND gman_pathtracermistwolight)
set_tests_properties(pathtracermistwolight PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# Light choice at a point on an emitter excludes that emitter. A camera-facing
# emitting disk under one distant light: the disk's own light-choice weight
# peaks on its own surface, so without the exclusion next-event estimation
# there wastes almost every draw and divides the rare survivor by a tiny
# probability. The same disk, matte, beside a second emitting sphere: a BSDF
# draw from the disk that lands on the sphere weighs itself against a
# light-choice probability that excludes the disk, so the MIS-on and MIS-off
# renders agree. See tests/pathtracerselfexclusion_test.cpp.
add_executable(gman_pathtracerselfexclusion pathtracerselfexclusion_test.cpp)
target_link_libraries(gman_pathtracerselfexclusion PRIVATE gman gman_internal_headers gman_pathtracer_objects)
add_dependencies(gman_pathtracerselfexclusion gman_matte)

add_test(NAME pathtracerselfexclusion COMMAND gman_pathtracerselfexclusion)
set_tests_properties(pathtracerselfexclusion PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# An area light seen through a glass pane counts once: next-event
# estimation's shadow ray and the straight walk of the BSDF draw carry it
# through the dielectric's shadowTransmittance, and a refracting
# BSDF-sampled bounce that lands on the same light is suppressed. See
# tests/pathtracerglasscount_test.cpp.
add_executable(gman_pathtracerglasscount pathtracerglasscount_test.cpp)
target_link_libraries(gman_pathtracerglasscount PRIVATE gman gman_internal_headers gman_pathtracer_objects)
add_dependencies(gman_pathtracerglasscount gman_matte gman_glass)

add_test(NAME pathtracerglasscount COMMAND gman_pathtracerglasscount)
set_tests_properties(pathtracerglasscount PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# The straight walk of a BSDF draw against gman::shadowWalk. See
# tests/pathtracerstraightwalk_test.cpp.
add_executable(gman_pathtracerstraightwalk pathtracerstraightwalk_test.cpp)
target_link_libraries(gman_pathtracerstraightwalk PRIVATE gman gman_internal_headers gman_pathtracer_objects)

add_test(NAME pathtracerstraightwalk COMMAND gman_pathtracerstraightwalk)
set_tests_properties(pathtracerstraightwalk PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# Each path through partly opaque surfaces carries its closed form. See
# tests/pathtraceropacity_test.cpp.
add_executable(gman_pathtraceropacity pathtraceropacity_test.cpp)
target_link_libraries(gman_pathtraceropacity PRIVATE gman gman_internal_headers gman_pathtracer_objects)

add_test(NAME pathtraceropacity COMMAND gman_pathtraceropacity)
set_tests_properties(pathtraceropacity PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# An index-matched pane keeps the mean and the noise of the floor behind it. See
# tests/pathtracerinvisiblepane_test.cpp.
add_executable(gman_pathtracerinvisiblepane pathtracerinvisiblepane_test.cpp)
target_link_libraries(gman_pathtracerinvisiblepane PRIVATE gman gman_internal_headers gman_pathtracer_objects)

add_test(NAME pathtracerinvisiblepane COMMAND gman_pathtracerinvisiblepane)
set_tests_properties(pathtracerinvisiblepane PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# The mean of light through glass. See tests/pathtracerglassmean_test.cpp.
add_executable(gman_pathtracerglassmean pathtracerglassmean_test.cpp)
target_link_libraries(gman_pathtracerglassmean PRIVATE gman gman_internal_headers gman_pathtracer_objects)

add_test(NAME pathtracerglassmean COMMAND gman_pathtracerglassmean)
set_tests_properties(pathtracerglassmean PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# The path tracer renders its rows through gman::parallelFor: an image
# byte-identical at one and at eight workers,
# the worker each row ran on, an equal dropped-path count at one, three and
# eight workers, one missing-texture warning however many workers ran, and a
# viewing system's camera calls through a const reference. See
# tests/pathtracerthreads_test.cpp.
add_executable(gman_pathtracerthreads pathtracerthreads_test.cpp)
target_link_libraries(gman_pathtracerthreads PRIVATE gman gman_internal_headers gman_pathtracer_objects)
add_dependencies(gman_pathtracerthreads gman_matte gman_paintedplastic)

add_test(NAME pathtracerthreads COMMAND gman_pathtracerthreads)
set_tests_properties(pathtracerthreads PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# The path tracer samples a slot in two stages under a positive
# PixelVariance: a pilot of minsamples paths sizes a fresh batch, the slot's
# whole estimate. See tests/pathtraceradaptive_test.cpp. The argument
# --measure times samples/materials.rib under several path counts and
# PixelVariance values and asserts nothing.
add_executable(gman_pathtraceradaptive pathtraceradaptive_test.cpp)
target_link_libraries(gman_pathtraceradaptive PRIVATE gman gman_internal_headers gman_pathtracer_objects
                      TIFF::TIFF)
add_dependencies(gman_pathtraceradaptive gman_matte)

add_test(NAME pathtraceradaptive COMMAND gman_pathtraceradaptive)
set_tests_properties(pathtraceradaptive PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# The path tracer's a-trous denoise filter on synthetic images: its noise
# reduction, edge preservation, kernel footprint, fixed point, non-finite
# exclusion and argument guards. See tests/denoise_test.cpp.
add_executable(gman_denoise denoise_test.cpp)
target_link_libraries(gman_denoise PRIVATE gman gman_internal_headers gman_pathtracer_objects)

add_test(NAME denoise COMMAND gman_denoise)
set_tests_properties(denoise PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# The path tracer's denoise stage: Option "pathtracer" "denoise" off by
# default, the first-hit albedo and normal guides, the verbose line, the
# parameter warnings and the worker count's bit-for-bit invariance. See
# tests/pathtracerdenoise_test.cpp.
add_executable(gman_pathtracerdenoise pathtracerdenoise_test.cpp)
target_link_libraries(gman_pathtracerdenoise PRIVATE gman gman_internal_headers gman_pathtracer_objects)
add_dependencies(gman_pathtracerdenoise gman_matte)

add_test(NAME pathtracerdenoise COMMAND gman_pathtracerdenoise)
set_tests_properties(pathtracerdenoise PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# A slot the path tracer stops under a positive PixelVariance averages to
# the fixed-count mean, shown on a hairline torus whose paths rarely hit it,
# and a slot's depth follows its fresh batch's coverage. See
# tests/pathtracerunbiased_test.cpp.
add_executable(gman_pathtracerunbiased pathtracerunbiased_test.cpp)
target_link_libraries(gman_pathtracerunbiased PRIVATE gman gman_internal_headers gman_pathtracer_objects)
add_dependencies(gman_pathtracerunbiased gman_matte)

add_test(NAME pathtracerunbiased COMMAND gman_pathtracerunbiased)
set_tests_properties(pathtracerunbiased PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# The z-buffer renders tests/rib/arealight_sphere.rib pixel for pixel as it
# would with every AreaLightSource request stripped out, without calling
# gman::emitters or special-casing an AreaLightSource-tagged primitive's own
# shading, and warns once per process, when the first shape under an area light
# arrives. The ray tracer lights from the area light: its render of the same
# fixture logs no such warning and differs from the stripped scene's.
# The test runs gman itself rather than linking against libgman directly.
# Registered twice, one add_test per renderer flag, as
# tests/worldnodisplay_test.cpp's own gman_worldnodisplay is. See
# tests/rendererarealightwarning_test.cpp.
add_executable(gman_rendererarealightwarning rendererarealightwarning_test.cpp)
target_link_libraries(gman_rendererarealightwarning PRIVATE gman TIFF::TIFF)
add_dependencies(gman_rendererarealightwarning gman_zbuffer gman_matte)

set(GMAN_RENDERERAREALIGHTWARNING_ZBUFFER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/rendererarealightwarning-zbuffer-run")
file(MAKE_DIRECTORY "${GMAN_RENDERERAREALIGHTWARNING_ZBUFFER_WORKDIR}")

add_test(NAME rendererarealightwarning_zbuffer
  COMMAND gman_rendererarealightwarning $<TARGET_FILE:gman_cli> gmanzbuffer "${CMAKE_CURRENT_SOURCE_DIR}/rib"
  WORKING_DIRECTORY "${GMAN_RENDERERAREALIGHTWARNING_ZBUFFER_WORKDIR}")
set_tests_properties(rendererarealightwarning_zbuffer PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

if(GMAN_BUILD_RAYTRACER)
  add_dependencies(gman_rendererarealightwarning gman_raytracer)

  set(GMAN_RENDERERAREALIGHTWARNING_RAYTRACER_WORKDIR
    "${CMAKE_CURRENT_BINARY_DIR}/rendererarealightwarning-raytracer-run")
  file(MAKE_DIRECTORY "${GMAN_RENDERERAREALIGHTWARNING_RAYTRACER_WORKDIR}")

  add_test(NAME rendererarealightwarning_raytracer
    COMMAND gman_rendererarealightwarning $<TARGET_FILE:gman_cli> gmanraytracer "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_RENDERERAREALIGHTWARNING_RAYTRACER_WORKDIR}")
  set_tests_properties(rendererarealightwarning_raytracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# tests/rib/arealight_polygon.rib tags two polygons with one
# AreaLightSource: one with a "P", one with only a "Cs". The z-buffer warns
# once. Its own working directory, as rendererarealightwarning_zbuffer's is.
# See tests/arealightpolygon_test.cpp.
add_executable(gman_arealightpolygon arealightpolygon_test.cpp)
target_link_libraries(gman_arealightpolygon PRIVATE gman TIFF::TIFF)
add_dependencies(gman_arealightpolygon gman_zbuffer gman_matte)

set(GMAN_AREALIGHTPOLYGON_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/arealightpolygon-run")
file(MAKE_DIRECTORY "${GMAN_AREALIGHTPOLYGON_WORKDIR}")

add_test(NAME arealightpolygon
  COMMAND gman_arealightpolygon $<TARGET_FILE:gman_cli> "${CMAKE_CURRENT_SOURCE_DIR}/rib"
  WORKING_DIRECTORY "${GMAN_AREALIGHTPOLYGON_WORKDIR}")
set_tests_properties(arealightpolygon PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# tests/rib/arealight_panel.rib tags a Polygon wound to light the camera and one
# wound away with one AreaLightSource: under gmanpathtracer and under
# gmanraytracer the first reads the light's intensity times its colour and the
# second reads black. One add_test per renderer flag, each in its own working
# directory, as arealightpolygon's is. See tests/arealightpanel_test.cpp.
if(GMAN_BUILD_PATHTRACER OR GMAN_BUILD_RAYTRACER)
  add_executable(gman_arealightpanel arealightpanel_test.cpp)
  target_link_libraries(gman_arealightpanel PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_arealightpanel gman_matte)
endif()

if(GMAN_BUILD_PATHTRACER)
  add_dependencies(gman_arealightpanel gman_pathtracer)

  set(GMAN_AREALIGHTPANEL_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/arealightpanel-run")
  file(MAKE_DIRECTORY "${GMAN_AREALIGHTPANEL_WORKDIR}")

  add_test(NAME arealightpanel
    COMMAND gman_arealightpanel $<TARGET_FILE:gman_cli> gmanpathtracer "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_AREALIGHTPANEL_WORKDIR}")
  set_tests_properties(arealightpanel PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

if(GMAN_BUILD_RAYTRACER)
  add_dependencies(gman_arealightpanel gman_raytracer)

  set(GMAN_AREALIGHTPANEL_RAYTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/arealightpanel-raytracer-run")
  file(MAKE_DIRECTORY "${GMAN_AREALIGHTPANEL_RAYTRACER_WORKDIR}")

  add_test(NAME arealightpanel_raytracer
    COMMAND gman_arealightpanel $<TARGET_FILE:gman_cli> gmanraytracer "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_AREALIGHTPANEL_RAYTRACER_WORKDIR}")
  set_tests_properties(arealightpanel_raytracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# tests/rib/arealight_farcard.rib lights a white card from 5.1 away with a disk
# of radius 0.1 whose camera-space coordinates are far below the card's: under
# gmanpathtracer and under gmanraytracer the mean at the card's centre is the
# closed form L r^2 / (d^2 + r^2) = 0.7686 within 2%.
# arealight_farcard_blocked.rib puts an opaque disk 0.001 in front of the
# emitter. The mean at the centre is black. One add_test per renderer flag, each
# in its working directory. See tests/arealightfarcard_test.cpp.
if(GMAN_BUILD_PATHTRACER OR GMAN_BUILD_RAYTRACER)
  add_executable(gman_arealightfarcard arealightfarcard_test.cpp)
  target_link_libraries(gman_arealightfarcard PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_arealightfarcard gman_matte)
endif()

if(GMAN_BUILD_PATHTRACER)
  add_dependencies(gman_arealightfarcard gman_pathtracer)

  set(GMAN_AREALIGHTFARCARD_PATHTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/arealightfarcard-pathtracer-run")
  file(MAKE_DIRECTORY "${GMAN_AREALIGHTFARCARD_PATHTRACER_WORKDIR}")

  add_test(NAME arealightfarcard_pathtracer
    COMMAND gman_arealightfarcard $<TARGET_FILE:gman_cli> gmanpathtracer "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_AREALIGHTFARCARD_PATHTRACER_WORKDIR}")
  set_tests_properties(arealightfarcard_pathtracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

if(GMAN_BUILD_RAYTRACER)
  add_dependencies(gman_arealightfarcard gman_raytracer)

  set(GMAN_AREALIGHTFARCARD_RAYTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/arealightfarcard-raytracer-run")
  file(MAKE_DIRECTORY "${GMAN_AREALIGHTFARCARD_RAYTRACER_WORKDIR}")

  add_test(NAME arealightfarcard_raytracer
    COMMAND gman_arealightfarcard $<TARGET_FILE:gman_cli> gmanraytracer "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_AREALIGHTFARCARD_RAYTRACER_WORKDIR}")
  set_tests_properties(arealightfarcard_raytracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# tests/rib/lightscope_*.rib put one spotlight over a matte floor: on for the
# floor, both renderers read the same lit floor over the frame's bottom third;
# switched off for it by Illuminate or scoped away from it by an AttributeEnd,
# every pixel of both renderers reads 0. See tests/lightscope_test.cpp.
if(GMAN_BUILD_PATHTRACER AND GMAN_BUILD_RAYTRACER)
  add_executable(gman_lightscope lightscope_test.cpp)
  target_link_libraries(gman_lightscope PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_lightscope gman_matte gman_pathtracer gman_raytracer)

  set(GMAN_LIGHTSCOPE_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/lightscope-run")
  file(MAKE_DIRECTORY "${GMAN_LIGHTSCOPE_WORKDIR}")

  add_test(NAME lightscope
    COMMAND gman_lightscope $<TARGET_FILE:gman_cli> "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_LIGHTSCOPE_WORKDIR}")
  set_tests_properties(lightscope PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# samples/greycard/greycard_<card>.rib puts three matte patches, 4%, 18% and
# 90% grey, or 0%, 18% and 100% on the range card, in an empty scene: each
# renderer reads each card whose light it renders at the closed-form 8-bit
# value. The z-buffer renders no area light, so it reads the other cards and
# none of the area cards; the ray tracer, the radiosity frame and the path
# tracer read them all. One add_test per card and renderer, each in its own
# working directory. Every renderer, the path tracer included, reads an
# ambientlight as the shader's ambient term, Ka and a closed box included. See
# tests/greycard_test.cpp.
add_executable(gman_greycard greycard_test.cpp)
target_link_libraries(gman_greycard PRIVATE gman TIFF::TIFF)
add_dependencies(gman_greycard gman_zbuffer gman_matte)

set(GMAN_GREYCARDS sun point ambient sun_ambient ambient_ka ambient_box range)
set(GMAN_AREA_GREYCARDS disk_near disk_far sphere_near sphere_far polygon_near polygon_far enclosure)

function(gman_add_greycard_tests renderer flag indirect)
  foreach(card IN LISTS ARGN)
    set(name greycard_${card}_${renderer})
    set(workdir "${CMAKE_CURRENT_BINARY_DIR}/${name}-run")
    file(MAKE_DIRECTORY "${workdir}")

    add_test(NAME ${name}
      COMMAND gman_greycard $<TARGET_FILE:gman_cli> ${flag} ${indirect}
                            "${CMAKE_SOURCE_DIR}/samples/greycard" ${card}
      WORKING_DIRECTORY "${workdir}")
    set_tests_properties(${name} PROPERTIES
      ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
      LABELS integration)
  endforeach()
endfunction()

gman_add_greycard_tests(zbuffer gmanzbuffer none ${GMAN_GREYCARDS})

if(GMAN_BUILD_RAYTRACER)
  add_dependencies(gman_greycard gman_raytracer)
  gman_add_greycard_tests(raytracer gmanraytracer none ${GMAN_GREYCARDS} ${GMAN_AREA_GREYCARDS})
endif()

if(GMAN_BUILD_RAYTRACER AND GMAN_BUILD_RADIOSITY)
  add_dependencies(gman_greycard gman_radiosity)
  gman_add_greycard_tests(radiosity gmanraytracer radiosity ${GMAN_GREYCARDS} ${GMAN_AREA_GREYCARDS})
endif()

if(GMAN_BUILD_PATHTRACER)
  add_dependencies(gman_greycard gman_pathtracer)
  gman_add_greycard_tests(pathtracer gmanpathtracer none ${GMAN_GREYCARDS} ${GMAN_AREA_GREYCARDS})
endif()

# A surface shader's BSDF: the Lambert-of-Cs default, albedo answered from
# rhoD, matte's Lambert lobe of Kd * Cs, the GGX closures of plastic,
# paintedplastic, metal and shinymetal, and mirror's and glass's delta
# closures, with every shader loaded through GMANAttributes::setSurface.
# add_dependencies below lists every plugin it loads, countingshader
# included: the loaded-default case needs it, since every shipped plugin
# overrides bsdf. Its own working directory, since the paintedplastic
# case writes and reads a texture file relative to cwd.
add_executable(gman_shaderbsdf shaderbsdf_test.cpp)
target_link_libraries(gman_shaderbsdf PRIVATE gman TIFF::TIFF)
add_dependencies(gman_shaderbsdf gman_matte gman_plastic gman_paintedplastic gman_metal gman_shinymetal gman_mirror
  gman_glass gman_countingshader)

set(GMAN_SHADERBSDF_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/shaderbsdf-run")
file(MAKE_DIRECTORY "${GMAN_SHADERBSDF_WORKDIR}")

add_test(NAME shaderbsdf COMMAND gman_shaderbsdf
  WORKING_DIRECTORY "${GMAN_SHADERBSDF_WORKDIR}")
set_tests_properties(shaderbsdf PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# Checks one image the install test's renders write: it opens as a TIFF of the
# width and height given and, with a fourth argument `lit`, carries a pixel
# with a nonzero colour channel. See tests/installimage_test.cpp.
add_executable(gman_installimage installimage_test.cpp)
target_link_libraries(gman_installimage PRIVATE TIFF::TIFF)

# Proves both halves of an installed gman, in the configuration ctest runs. The
# headers the install writes directly under include/gman are exactly the ones
# tests/installed_headers.txt lists, so a header that appears or disappears
# fails the test by name. The library folder holds exactly one file under the
# core library's name, the shared library or, on Windows, its import library,
# so that library cannot install under another name; on Windows the shared
# library installs in bin beside gman. The installed gman renders every shipped
# shader (matte, plastic, metal, paintedplastic, shinymetal) from a fresh cmake
# --install prefix, then the ray tracer, the path tracer and the ray tracer's
# radiosity pass, each from the plugin that loads it by bare name.
# gman_installimage checks every one of those images at the size its fixture
# gives. tests/rib/smoke.rib then renders under every installed renderer, each
# image the size of its Format and carrying a lit pixel, and a guard fails when
# the prefix installs a renderer no row renders. An unrelated CMake project
# then finds the prefix with find_package(gman) and builds four programs: one
# links gman::gman alone and compiles <gman/ri.h>, one links gman::gman_ray
# alone and calls into libgman_ray, one links gman::gman_raster alone and calls
# into libgman_raster, and one links all three, renders a lit sphere and calls
# into each library; the include path and core link of the ray and raster
# programs reach them through the library's public dependency. It also builds,
# without loading, a surface shader plugin and a displacement shader plugin
# against libgman and a renderer plugin against libgman and libgman_ray. The
# parent's CMAKE_MODULE_LINKER_FLAGS reach that project, so its plugins link as
# the parent's own do. See tests/install_test.cmake for the steps and
# tests/install/ for the consumer project it builds.
#
# The script takes the platform facts that name files as arguments: the
# executable, shared library and plugin names, the folder the plugins install
# in, whether the generator is multi-config and the configuration ctest runs,
# and the platform, toolset and toolchain file the consumer's configure repeats.
# On Windows the core library's link file is its import library and a
# program finds the shared libraries in the bin folder; elsewhere both are the
# shared library, which lives in the library folder.
#
# cmake --install (step 1) reads the gmanrib plugin file from the build tree,
# so this carries the same RESOURCE_LOCK as the ribwriter tests above.
#
# No ENVIRONMENT property: see tests/install_test.cmake's step 2 for why.
set(GMAN_INSTALL_LINK_LIBRARY_PREFIX "${CMAKE_SHARED_LIBRARY_PREFIX}")
set(GMAN_INSTALL_PATH_LIBRARY_DIR "")
if(WIN32)
  set(GMAN_INSTALL_LINK_LIBRARY_PREFIX "${CMAKE_IMPORT_LIBRARY_PREFIX}")
  set(GMAN_INSTALL_PATH_LIBRARY_DIR "${CMAKE_INSTALL_BINDIR}")
endif()
get_property(GMAN_INSTALL_MULTI_CONFIG GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
add_test(NAME install
  COMMAND "${CMAKE_COMMAND}"
          -D "GMAN_BUILD_DIR=${CMAKE_BINARY_DIR}"
          -D "GMAN_SOURCE_DIR=${CMAKE_SOURCE_DIR}"
          -D "GMAN_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/install-run/prefix"
          -D "GMAN_RENDER_DIR=${CMAKE_CURRENT_BINARY_DIR}/install-run/render"
          -D "GMAN_CONSUMER_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/install"
          -D "GMAN_CONSUMER_BUILD_DIR=${CMAKE_CURRENT_BINARY_DIR}/install-run/consumer-build"
          -D "GMAN_BINDIR=${CMAKE_INSTALL_BINDIR}"
          -D "GMAN_LIBDIR=${CMAKE_INSTALL_LIBDIR}"
          -D "GMAN_PLUGIN_DIR=${GMAN_PLUGIN_INSTALL_DIR}"
          -D "GMAN_PATH_LIBRARY_DIR=${GMAN_INSTALL_PATH_LIBRARY_DIR}"
          -D "GMAN_VERSION=${PROJECT_VERSION}"
          -D "GMAN_EXECUTABLE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}"
          -D "GMAN_SHARED_LIBRARY_PREFIX=${CMAKE_SHARED_LIBRARY_PREFIX}"
          -D "GMAN_SHARED_LIBRARY_SUFFIX=${CMAKE_SHARED_LIBRARY_SUFFIX}"
          -D "GMAN_LINK_LIBRARY_PREFIX=${GMAN_INSTALL_LINK_LIBRARY_PREFIX}"
          -D "GMAN_PLUGIN_PREFIX=${CMAKE_SHARED_MODULE_PREFIX}"
          -D "GMAN_PLUGIN_SUFFIX=${CMAKE_SHARED_MODULE_SUFFIX}"
          -D "GMAN_GENERATOR=${CMAKE_GENERATOR}"
          -D "GMAN_GENERATOR_PLATFORM=${CMAKE_GENERATOR_PLATFORM}"
          -D "GMAN_GENERATOR_TOOLSET=${CMAKE_GENERATOR_TOOLSET}"
          -D "GMAN_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}"
          -D "GMAN_MULTI_CONFIG=${GMAN_INSTALL_MULTI_CONFIG}"
          -D "GMAN_CONFIG=$<CONFIG>"
          -D "GMAN_C_COMPILER=${CMAKE_C_COMPILER}"
          -D "GMAN_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
          -D "GMAN_BUILD_TYPE=${CMAKE_BUILD_TYPE}"
          -D "GMAN_CXX_FLAGS=${CMAKE_CXX_FLAGS}"
          -D "GMAN_EXE_LINKER_FLAGS=${CMAKE_EXE_LINKER_FLAGS}"
          -D "GMAN_MODULE_LINKER_FLAGS=${CMAKE_MODULE_LINKER_FLAGS}"
          -D "GMAN_HAS_RAYTRACER=${GMAN_BUILD_RAYTRACER}"
          -D "GMAN_HAS_PATHTRACER=${GMAN_BUILD_PATHTRACER}"
          -D "GMAN_HAS_RADIOSITY=${GMAN_BUILD_RADIOSITY}"
          -D "GMAN_INSTALLED_HEADERS_MANIFEST=${CMAKE_CURRENT_SOURCE_DIR}/installed_headers.txt"
          -D "GMAN_IMAGECHECK=$<TARGET_FILE:gman_installimage>"
          -P "${CMAKE_CURRENT_SOURCE_DIR}/install_test.cmake")
set_tests_properties(install PROPERTIES
  LABELS integration
  RESOURCE_LOCK gmanrib_plugin_file)

# gmanmath.h's shading language functions -- radians, atan, mod and round --
# meet their definitions and IEEE 754 edges. See tests/gmanmath_test.cpp.
add_executable(gman_gmanmath gmanmath_test.cpp)
target_link_libraries(gman_gmanmath PRIVATE gman)

add_test(NAME gmanmath COMMAND gman_gmanmath)
set_tests_properties(gmanmath PROPERTIES
  LABELS unit)

# GMANMod(-4, 2) answers 2: a negative multiple of b is congruent to 0
# under RSL mod(a, b) = a - b * floor(a / b). Pins the wanted behavior;
# WILL_FAIL until GMANMod follows the definition for a negative dividend.
add_executable(gman_gmanmathmodmultiple gmanmathmodmultiple_test.cpp)
target_link_libraries(gman_gmanmathmodmultiple PRIVATE gman)

add_test(NAME gmanmathmodmultiple COMMAND gman_gmanmathmodmultiple)
set_tests_properties(gmanmathmodmultiple PROPERTIES
  WILL_FAIL TRUE
  LABELS unit)

# GMANMod(5, -3) and GMANMod(-5, -3) answer 2 and -5 where RSL mod(a, b) =
# a - b * floor(a / b) gives -1 and -2: a negative divisor is treated as
# positive. Pins the wanted behavior; WILL_FAIL until GMANMod follows the
# definition for a negative divisor.
add_executable(gman_gmanmathmodnegativedivisor gmanmathmodnegativedivisor_test.cpp)
target_link_libraries(gman_gmanmathmodnegativedivisor PRIVATE gman)

add_test(NAME gmanmathmodnegativedivisor COMMAND gman_gmanmathmodnegativedivisor)
set_tests_properties(gmanmathmodnegativedivisor PROPERTIES
  WILL_FAIL TRUE
  LABELS unit)

# gman::InvertibleMatrix pairs a placement with its inverse; its transformNormal
# applies the inverse transpose. See tests/invertiblematrix_test.cpp.
add_executable(gman_invertiblematrix invertiblematrix_test.cpp)
target_link_libraries(gman_invertiblematrix PRIVATE gman)

add_test(NAME invertiblematrix COMMAND gman_invertiblematrix)
set_tests_properties(invertiblematrix PROPERTIES
  LABELS unit)

# A request out of place is reported by name and ignored; a block request out of place stops the file.
# A file that makes no picture ends with one line saying so.
add_executable(gman_outofmode outofmode_test.cpp)
target_link_libraries(gman_outofmode PRIVATE gman gman_internal_headers TIFF::TIFF)
add_dependencies(gman_outofmode gman_zbuffer)

set(GMAN_OUTOFMODE_ZBUFFER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/outofmode-zbuffer-run")
file(MAKE_DIRECTORY "${GMAN_OUTOFMODE_ZBUFFER_WORKDIR}")

add_test(NAME outofmode_zbuffer
  COMMAND gman_outofmode $<TARGET_FILE:gman_cli>
                         "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                         gmanzbuffer
  WORKING_DIRECTORY "${GMAN_OUTOFMODE_ZBUFFER_WORKDIR}")
set_tests_properties(outofmode_zbuffer PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

if(GMAN_BUILD_RAYTRACER)
  add_dependencies(gman_outofmode gman_raytracer)

  set(GMAN_OUTOFMODE_RAYTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/outofmode-raytracer-run")
  file(MAKE_DIRECTORY "${GMAN_OUTOFMODE_RAYTRACER_WORKDIR}")

  add_test(NAME outofmode_raytracer
    COMMAND gman_outofmode $<TARGET_FILE:gman_cli>
                           "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                           gmanraytracer
    WORKING_DIRECTORY "${GMAN_OUTOFMODE_RAYTRACER_WORKDIR}")
  set_tests_properties(outofmode_raytracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# glass's eta, Kr and Kt move the ray tracer and the path tracer alike: a pane,
# a sphere and a shadowed receiver render under both renderers, cropped to one
# block, beside twins that drop the reflected panel, the backdrop or the pane.
# Needs both renderers. See tests/glassparams_test.cpp.
if(GMAN_BUILD_RAYTRACER AND GMAN_BUILD_PATHTRACER)
  add_executable(gman_glassparams glassparams_test.cpp)
  target_link_libraries(gman_glassparams PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_glassparams gman_raytracer gman_pathtracer gman_glass gman_matte)

  set(GMAN_GLASSPARAMS_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/glassparams-run")
  file(MAKE_DIRECTORY "${GMAN_GLASSPARAMS_WORKDIR}")

  add_test(NAME glassparams
    COMMAND gman_glassparams $<TARGET_FILE:gman_cli>
                             "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_GLASSPARAMS_WORKDIR}")
  set_tests_properties(glassparams PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# A parametric surface names the edges it closes onto each other and collapses
# to a point, and each declaration matches the geometry both ways. See
# tests/parametricedges_test.cpp.
add_executable(gman_parametricedges parametricedges_test.cpp)
target_link_libraries(gman_parametricedges PRIVATE gman)

add_test(NAME parametricedges COMMAND gman_parametricedges)
set_tests_properties(parametricedges PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# The z-buffer's dicer gives every vertex a parametric surface closes or collapses onto one position, bit for bit,
# and keeps every face normal valid on a collapsed edge. See tests/diceweld_test.cpp.
add_executable(gman_diceweld diceweld_test.cpp)
target_link_libraries(gman_diceweld PRIVATE gman gman_raster)

add_test(NAME diceweld COMMAND gman_diceweld)
set_tests_properties(diceweld PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# A transparent full quadric before a red opaque quad composites once across its seam and its poles, under the
# z-buffer and the ray tracer, and the closing column of a disk keeps its own texture coordinate. See
# tests/diceweldrender_test.cpp.
add_executable(gman_diceweldrender diceweldrender_test.cpp)
target_link_libraries(gman_diceweldrender PRIVATE gman TIFF::TIFF)
add_dependencies(gman_diceweldrender gman_matte gman_paintedplastic gman_zbuffer)

set(GMAN_DICEWELDRENDER_ZBUFFER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/diceweldrender-zbuffer-run")
file(MAKE_DIRECTORY "${GMAN_DICEWELDRENDER_ZBUFFER_WORKDIR}")

add_test(NAME diceweldrender_zbuffer
  COMMAND gman_diceweldrender $<TARGET_FILE:gman_cli>
                              "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                              gmanzbuffer sphere disk paraboloid pole texture
  WORKING_DIRECTORY "${GMAN_DICEWELDRENDER_ZBUFFER_WORKDIR}")
set_tests_properties(diceweldrender_zbuffer PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

if(GMAN_BUILD_RAYTRACER)
  add_dependencies(gman_diceweldrender gman_raytracer)

  set(GMAN_DICEWELDRENDER_RAYTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/diceweldrender-raytracer-run")
  file(MAKE_DIRECTORY "${GMAN_DICEWELDRENDER_RAYTRACER_WORKDIR}")

  add_test(NAME diceweldrender_raytracer
    COMMAND gman_diceweldrender $<TARGET_FILE:gman_cli>
                                "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                                gmanraytracer sphere disk paraboloid
    WORKING_DIRECTORY "${GMAN_DICEWELDRENDER_RAYTRACER_WORKDIR}")
  set_tests_properties(diceweldrender_raytracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# The ray tracer and the path tracer read one direct radiance: on the floor under
# a point light and under a distant light each reads Kd * Cs * Cl * N.L. Linked
# against both renderers' objects. See tests/exposuredirect_test.cpp.
add_executable(gman_exposuredirect exposuredirect_test.cpp)
target_link_libraries(gman_exposuredirect PRIVATE gman gman_internal_headers
  gman_raytracer_objects gman_pathtracer_objects)
add_dependencies(gman_exposuredirect gman_matte)

add_test(NAME exposuredirect COMMAND gman_exposuredirect)
set_tests_properties(exposuredirect PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# Both renderers read Cs * L on a sphere lit by an ambientlight when Ka is 1:
# each adds the shader's ambient term, Ka * Cs * L.
# See tests/exposureambient_test.cpp.
add_executable(gman_exposureambient exposureambient_test.cpp)
target_link_libraries(gman_exposureambient PRIVATE gman gman_internal_headers
  gman_raytracer_objects gman_pathtracer_objects)
add_dependencies(gman_exposureambient gman_matte)

add_test(NAME exposureambient COMMAND gman_exposureambient)
set_tests_properties(exposureambient PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# A dome light (LightSource "domelight") is a uniform radiance applied through
# diffuse() alone: the light, the sums of the environment, the emitter list and
# a matte sphere under a dome light of radiance 0.8, whose fully covered pixels
# are Kd * Cs * L in the ray tracer. The same sphere rendered from
# tests/rib/domelight.rib has fully covered pixels of Kd * Cs * L in the
# z-buffer. See tests/domelight_test.cpp.
add_executable(gman_domelight domelight_test.cpp)
target_link_libraries(gman_domelight PRIVATE gman gman_internal_headers
  gman_raytracer_objects gman_pathtracer_objects TIFF::TIFF)
add_dependencies(gman_domelight gman_matte gman_zbuffer)

add_test(NAME domelight COMMAND gman_domelight)
set_tests_properties(domelight PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

set(GMAN_DOMELIGHT_ZBUFFER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/domelight-zbuffer-run")
file(MAKE_DIRECTORY "${GMAN_DOMELIGHT_ZBUFFER_WORKDIR}")

add_test(NAME domelight_zbuffer
  COMMAND gman_domelight $<TARGET_FILE:gman_cli> "${CMAKE_CURRENT_SOURCE_DIR}/rib"
  WORKING_DIRECTORY "${GMAN_DOMELIGHT_ZBUFFER_WORKDIR}")
set_tests_properties(domelight_zbuffer PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# A dome light is shadowed wherever diffuse() runs with an occluder whose
# domeLightSamples() is positive. On a floor beside a wall the result is within
# 5 sigma of the closed form of the cosine-weighted visible fraction of the
# dome light, through diffuse() against a bvh, the radiosity solver and the
# ray tracer, with and without an area light under the floor. Option
# "raytracer" "integer lightsamples" sets the number of rays, and with the
# radiosity pass on the indirect term uses it. It loads libradiosity.so, so it
# builds only where the radiosity plugin does. See
# tests/domelightshadow_test.cpp.
if(GMAN_BUILD_RADIOSITY)
  add_executable(gman_domelightshadow domelightshadow_test.cpp)
  target_link_libraries(gman_domelightshadow PRIVATE gman gman_internal_headers
    gman_raytracer_objects gman_pathtracer_objects gman_radiosity_objects)
  add_dependencies(gman_domelightshadow gman_matte gman_radiosity)

  add_test(NAME domelightshadow COMMAND gman_domelightshadow)
  set_tests_properties(domelightshadow PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# The ambient sphere with Ka 0.25: both renderers read Ka * Cs * L, the
# shader's own ambient term. See tests/exposureambientka_test.cpp.
add_executable(gman_exposureambientka exposureambientka_test.cpp)
target_link_libraries(gman_exposureambientka PRIVATE gman gman_internal_headers
  gman_raytracer_objects gman_pathtracer_objects)
add_dependencies(gman_exposureambientka gman_matte)

add_test(NAME exposureambientka COMMAND gman_exposureambientka)
set_tests_properties(exposureambientka PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# A closed diffuse sphere lit from its centre: the ray tracer follows no bounce
# and reads rho * I / R^2, and the path tracer reads 1 / (1 - rho) times that.
# See tests/exposurebounce_test.cpp.
add_executable(gman_exposurebounce exposurebounce_test.cpp)
target_link_libraries(gman_exposurebounce PRIVATE gman gman_internal_headers
  gman_raytracer_objects gman_pathtracer_objects)
add_dependencies(gman_exposurebounce gman_matte)

add_test(NAME exposurebounce COMMAND gman_exposurebounce)
set_tests_properties(exposurebounce PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# A closed sphere lit by an ambientlight alone: both renderers read Ka * Cs * L
# on every pixel, since an ambient term has no direction for geometry to block.
# See tests/exposureambientclosed_test.cpp.
add_executable(gman_exposureambientclosed exposureambientclosed_test.cpp)
target_link_libraries(gman_exposureambientclosed PRIVATE gman gman_internal_headers
  gman_raytracer_objects gman_pathtracer_objects)
add_dependencies(gman_exposureambientclosed gman_matte)

add_test(NAME exposureambientclosed COMMAND gman_exposureambientclosed)
set_tests_properties(exposureambientclosed PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# A floor, a back wall and a plastic sphere under a distantlight and an
# ambientlight: each renderer adds Ka * Cs * L at every pixel, wherever the eye
# sees a surface. See tests/exposureambientcorner_test.cpp.
add_executable(gman_exposureambientcorner exposureambientcorner_test.cpp)
target_link_libraries(gman_exposureambientcorner PRIVATE gman gman_internal_headers
  gman_raytracer_objects gman_pathtracer_objects)
add_dependencies(gman_exposureambientcorner gman_matte gman_plastic)

add_test(NAME exposureambientcorner COMMAND gman_exposureambientcorner)
set_tests_properties(exposureambientcorner PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# A mirror floor facing a matte wall under an ambientlight alone: every mirror
# pixel reads the wall's Ka * Cs * L, the ambient term at the hit a mirror
# chain reaches. See tests/exposureambientmirror_test.cpp.
add_executable(gman_exposureambientmirror exposureambientmirror_test.cpp)
target_link_libraries(gman_exposureambientmirror PRIVATE gman gman_internal_headers
  gman_raytracer_objects gman_pathtracer_objects)
add_dependencies(gman_exposureambientmirror gman_matte gman_mirror)

add_test(NAME exposureambientmirror COMMAND gman_exposureambientmirror)
set_tests_properties(exposureambientmirror PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# Four glass panes in front of a matte card lit by an ambientlight alone: the
# path tracer's eta scale holds the roulette survival probability at 1 and
# scales the card's ambient term. See tests/pathtraceretascale_test.cpp.
add_executable(gman_pathtraceretascale pathtraceretascale_test.cpp)
target_link_libraries(gman_pathtraceretascale PRIVATE gman gman_internal_headers
  gman_raytracer_objects gman_pathtracer_objects)
add_dependencies(gman_pathtraceretascale gman_matte gman_glass)

add_test(NAME pathtraceretascale COMMAND gman_pathtraceretascale)
set_tests_properties(pathtraceretascale PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# A half-opaque matte square in front of a matte wall under an ambientlight
# alone: every pixel through the square reads the layers' composited ambient
# terms, at four paths per sample and at one. See
# tests/exposureambientlayer_test.cpp.
add_executable(gman_exposureambientlayer exposureambientlayer_test.cpp)
target_link_libraries(gman_exposureambientlayer PRIVATE gman gman_internal_headers
  gman_raytracer_objects gman_pathtracer_objects)
add_dependencies(gman_exposureambientlayer gman_matte)

add_test(NAME exposureambientlayer COMMAND gman_exposureambientlayer)
set_tests_properties(exposureambientlayer PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# tests/rib/exposure_direct.rib, the floor under one point light with Exposure
# 1.5 2.2, rendered under gmanraytracer and under gmanpathtracer: over the
# floor pixels the two 8-bit images' mean levels agree within one level per
# channel. See tests/exposurerib_test.cpp.
if(GMAN_BUILD_RAYTRACER AND GMAN_BUILD_PATHTRACER)
  add_executable(gman_exposurerib exposurerib_test.cpp)
  target_link_libraries(gman_exposurerib PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_exposurerib gman_matte gman_raytracer gman_pathtracer)

  set(GMAN_EXPOSURERIB_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/exposurerib-run")
  file(MAKE_DIRECTORY "${GMAN_EXPOSURERIB_WORKDIR}")

  add_test(NAME exposurerib
    COMMAND gman_exposurerib $<TARGET_FILE:gman_cli> "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_EXPOSURERIB_WORKDIR}")
  set_tests_properties(exposurerib PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# tests/rib/portraitframe.rib, a sphere centred in an 80 x 100 frame, renders
# 80 x 100 under the z-buffer, the ray tracer and the path tracer with the
# sphere round, centred and as wide as in the same scene at 80 x 80. See
# tests/portraitframe_test.cpp.
if(GMAN_BUILD_RAYTRACER AND GMAN_BUILD_PATHTRACER)
  add_executable(gman_portraitframe portraitframe_test.cpp)
  target_link_libraries(gman_portraitframe PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_portraitframe gman_zbuffer gman_matte gman_raytracer gman_pathtracer)

  set(GMAN_PORTRAITFRAME_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/portraitframe-run")
  file(MAKE_DIRECTORY "${GMAN_PORTRAITFRAME_WORKDIR}")

  add_test(NAME portraitframe
    COMMAND gman_portraitframe $<TARGET_FILE:gman_cli> "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_PORTRAITFRAME_WORKDIR}")
  set_tests_properties(portraitframe PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# GMANRIBTokenize::getNext stamps each token with the line of its first
# character. See tests/ribtokenizerline_test.cpp.
add_executable(gman_ribtokenizerline ribtokenizerline_test.cpp)
target_link_libraries(gman_ribtokenizerline PRIVATE gman gman_internal_headers)

add_test(NAME ribtokenizerline COMMAND gman_ribtokenizerline)
set_tests_properties(ribtokenizerline PROPERTIES LABELS unit)

# Every error reported while gman parses a RIB names its file and line. See
# tests/riberrorlocation_test.cpp.
add_executable(gman_riberrorlocation riberrorlocation_test.cpp)
add_dependencies(gman_riberrorlocation gman_zbuffer gman_matte gman_plastic)

set(GMAN_RIBERRORLOCATION_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/riberrorlocation-run")
file(MAKE_DIRECTORY "${GMAN_RIBERRORLOCATION_WORKDIR}")

add_test(NAME riberrorlocation
  COMMAND gman_riberrorlocation $<TARGET_FILE:gman_cli>
  WORKING_DIRECTORY "${GMAN_RIBERRORLOCATION_WORKDIR}")
set_tests_properties(riberrorlocation PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# GMANRIBParse::parse publishes a location while it runs and none after it
# returns or throws. See tests/riblocationscope_test.cpp.
add_executable(gman_riblocationscope riblocationscope_test.cpp
  "${CMAKE_SOURCE_DIR}/libgmanrib/gmanascii.cpp")
target_include_directories(gman_riblocationscope PRIVATE "${CMAKE_SOURCE_DIR}/libgmanrib")
target_link_libraries(gman_riblocationscope PRIVATE gman gman_internal_headers)

set(GMAN_RIBLOCATIONSCOPE_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/riblocationscope-run")
file(MAKE_DIRECTORY "${GMAN_RIBLOCATIONSCOPE_WORKDIR}")

add_test(NAME riblocationscope
  COMMAND gman_riblocationscope
  WORKING_DIRECTORY "${GMAN_RIBLOCATIONSCOPE_WORKDIR}")
set_tests_properties(riblocationscope PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# Each row of the RIB parser's request table runs its own function. See
# tests/ribrequesttable_test.cpp.
add_executable(gman_ribrequesttable ribrequesttable_test.cpp
  "${CMAKE_SOURCE_DIR}/libgmanrib/gmanascii.cpp")
target_include_directories(gman_ribrequesttable PRIVATE "${CMAKE_SOURCE_DIR}/libgmanrib")
target_link_libraries(gman_ribrequesttable PRIVATE gman gman_internal_headers)

set(GMAN_RIBREQUESTTABLE_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/ribrequesttable-run")
file(MAKE_DIRECTORY "${GMAN_RIBREQUESTTABLE_WORKDIR}")

add_test(NAME ribrequesttable
  COMMAND gman_ribrequesttable
  WORKING_DIRECTORY "${GMAN_RIBREQUESTTABLE_WORKDIR}")
set_tests_properties(ribrequesttable PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# A GMANLoadable built over libgman/gmanmodulenone.cpp throws a GMANError naming the
# missing dynamic loading for any path. The test compiles libgman/gmanloadable.cpp and
# libgman/gmanmodulenone.cpp itself and does not link gman. See
# tests/loadablewithoutlibdl_test.cpp.
add_executable(gman_loadablewithoutlibdl loadablewithoutlibdl_test.cpp
  "${CMAKE_SOURCE_DIR}/libgman/gmanloadable.cpp"
  "${CMAKE_SOURCE_DIR}/libgman/gmanmodulenone.cpp")
target_include_directories(gman_loadablewithoutlibdl PRIVATE
  "$<TARGET_PROPERTY:gman,INTERFACE_INCLUDE_DIRECTORIES>")
target_compile_definitions(gman_loadablewithoutlibdl PRIVATE gman_EXPORTS)

add_test(NAME loadablewithoutlibdl COMMAND gman_loadablewithoutlibdl)
set_tests_properties(loadablewithoutlibdl PROPERTIES
  LABELS unit)

# tests/rib/translucent_backlit_behind.rib and translucent_backlit_front.rib put a
# translucent square under one distant light at cos theta 0.8, behind the square and in
# front of it. Under gmanraytracer and under gmanpathtracer the centre of the square is
# Kt * Cs * Cl * cos lit from behind and Kd * Cs * Cl * cos lit from in front, each within
# one 8-bit level. One add_test per renderer flag, each in a separate working directory.
# See tests/translucentbacklit_test.cpp.
if(GMAN_BUILD_PATHTRACER OR GMAN_BUILD_RAYTRACER)
  add_executable(gman_translucentbacklit translucentbacklit_test.cpp)
  target_link_libraries(gman_translucentbacklit PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_translucentbacklit gman_translucent)
endif()

if(GMAN_BUILD_PATHTRACER)
  add_dependencies(gman_translucentbacklit gman_pathtracer)

  set(GMAN_TRANSLUCENTBACKLIT_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/translucentbacklit-run")
  file(MAKE_DIRECTORY "${GMAN_TRANSLUCENTBACKLIT_WORKDIR}")

  add_test(NAME translucentbacklit
    COMMAND gman_translucentbacklit $<TARGET_FILE:gman_cli> gmanpathtracer "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_TRANSLUCENTBACKLIT_WORKDIR}")
  set_tests_properties(translucentbacklit PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

if(GMAN_BUILD_RAYTRACER)
  add_dependencies(gman_translucentbacklit gman_raytracer)

  set(GMAN_TRANSLUCENTBACKLIT_RAYTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/translucentbacklit-raytracer-run")
  file(MAKE_DIRECTORY "${GMAN_TRANSLUCENTBACKLIT_RAYTRACER_WORKDIR}")

  add_test(NAME translucentbacklit_raytracer
    COMMAND gman_translucentbacklit $<TARGET_FILE:gman_cli> gmanraytracer "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_TRANSLUCENTBACKLIT_RAYTRACER_WORKDIR}")
  set_tests_properties(translucentbacklit_raytracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# tests/rib/translucent_clamp.rib gives the translucent shader Kd 0.8 and Kt 0.5. Under
# gmanraytracer Kt clamps to 0.2. The centre of the square is 0.2 * Cs * Cl * cos. The
# render logs one warning naming the values given and used. Kd 0.3 with Kt 0.6, Kd 0.6
# with Kt 0.4 and Kd 0.8 with no Kt given log none. See tests/translucentclamp_test.cpp.
if(GMAN_BUILD_RAYTRACER)
  add_executable(gman_translucentclamp translucentclamp_test.cpp)
  target_link_libraries(gman_translucentclamp PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_translucentclamp gman_translucent gman_raytracer)

  set(GMAN_TRANSLUCENTCLAMP_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/translucentclamp-run")
  file(MAKE_DIRECTORY "${GMAN_TRANSLUCENTCLAMP_WORKDIR}")

  add_test(NAME translucentclamp
    COMMAND gman_translucentclamp $<TARGET_FILE:gman_cli> "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_TRANSLUCENTCLAMP_WORKDIR}")
  set_tests_properties(translucentclamp PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# tests/rib/backlit_specular_behind.rib and backlit_specular_front.rib light a two-sided
# plastic plane (Ks 1) by one point light behind it and one in front of it. The centre of the
# plane reads black lit from behind and above black lit from in front, under gmanzbuffer and
# under gmanraytracer. tests/rib/backlit_specular_area.rib puts an area light behind the plane;
# gmanraytracer reads black there, and gmanzbuffer drops area lights from shading, so it has
# no such case. One add_test per renderer flag, each in a separate working directory. See
# tests/backlitspecular_test.cpp.
add_executable(gman_backlitspecular backlitspecular_test.cpp)
target_link_libraries(gman_backlitspecular PRIVATE gman TIFF::TIFF)
add_dependencies(gman_backlitspecular gman_plastic gman_zbuffer)

set(GMAN_BACKLITSPECULAR_ZBUFFER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/backlitspecular-zbuffer-run")
file(MAKE_DIRECTORY "${GMAN_BACKLITSPECULAR_ZBUFFER_WORKDIR}")

add_test(NAME backlitspecular_zbuffer
  COMMAND gman_backlitspecular $<TARGET_FILE:gman_cli> gmanzbuffer "${CMAKE_CURRENT_SOURCE_DIR}/rib"
  WORKING_DIRECTORY "${GMAN_BACKLITSPECULAR_ZBUFFER_WORKDIR}")
set_tests_properties(backlitspecular_zbuffer PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

if(GMAN_BUILD_RAYTRACER)
  add_dependencies(gman_backlitspecular gman_raytracer)

  set(GMAN_BACKLITSPECULAR_RAYTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/backlitspecular-raytracer-run")
  file(MAKE_DIRECTORY "${GMAN_BACKLITSPECULAR_RAYTRACER_WORKDIR}")

  add_test(NAME backlitspecular_raytracer
    COMMAND gman_backlitspecular $<TARGET_FILE:gman_cli> gmanraytracer "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_BACKLITSPECULAR_RAYTRACER_WORKDIR}")
  set_tests_properties(backlitspecular_raytracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# tests/rib/translucent_indirect.rib puts a translucent wall (Kd 1, Kt 0) in a room lit by
# one spotlight aimed at the floor, so the wall's light is indirect alone. Under
# gmanraytracer with the radiosity pass the centre of the wall equals the centre of
# translucent_indirect_matte.rib's matte wall. tests/rib/translucent_sheet_lit_panel.rib
# is the same under the pass as without it. See tests/translucentradiosity_test.cpp.
if(GMAN_BUILD_RAYTRACER AND GMAN_BUILD_RADIOSITY)
  add_executable(gman_translucentradiosity translucentradiosity_test.cpp)
  target_link_libraries(gman_translucentradiosity PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_translucentradiosity gman_translucent gman_matte gman_raytracer gman_radiosity)

  set(GMAN_TRANSLUCENTRADIOSITY_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/translucentradiosity-run")
  file(MAKE_DIRECTORY "${GMAN_TRANSLUCENTRADIOSITY_WORKDIR}")

  add_test(NAME translucentradiosity
    COMMAND gman_translucentradiosity $<TARGET_FILE:gman_cli> "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_TRANSLUCENTRADIOSITY_WORKDIR}")
  set_tests_properties(translucentradiosity PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# tests/rib/translucent_sheet*.rib put a translucent sheet between a distant light and a
# white matte receiver. Under gmanraytracer and under gmanpathtracer the receiver is
# Kt * E * F behind a sheet of Os 1, E * ((1 - Os) + Os * Kt) * F behind one of Os 0.5 and
# 0 behind one of Kt 0, F being the fraction of its hemisphere the sheet covers. One
# add_test per renderer flag, each in a separate working directory. See
# tests/translucentshadow_test.cpp.
if(GMAN_BUILD_PATHTRACER OR GMAN_BUILD_RAYTRACER)
  add_executable(gman_translucentshadow translucentshadow_test.cpp)
  target_link_libraries(gman_translucentshadow PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_translucentshadow gman_translucent gman_matte)
endif()

if(GMAN_BUILD_PATHTRACER)
  add_dependencies(gman_translucentshadow gman_pathtracer)

  set(GMAN_TRANSLUCENTSHADOW_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/translucentshadow-run")
  file(MAKE_DIRECTORY "${GMAN_TRANSLUCENTSHADOW_WORKDIR}")

  add_test(NAME translucentshadow
    COMMAND gman_translucentshadow $<TARGET_FILE:gman_cli> gmanpathtracer "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_TRANSLUCENTSHADOW_WORKDIR}")
  set_tests_properties(translucentshadow PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

if(GMAN_BUILD_RAYTRACER)
  add_dependencies(gman_translucentshadow gman_raytracer)

  set(GMAN_TRANSLUCENTSHADOW_RAYTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/translucentshadow-raytracer-run")
  file(MAKE_DIRECTORY "${GMAN_TRANSLUCENTSHADOW_RAYTRACER_WORKDIR}")

  add_test(NAME translucentshadow_raytracer
    COMMAND gman_translucentshadow $<TARGET_FILE:gman_cli> gmanraytracer "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_TRANSLUCENTSHADOW_RAYTRACER_WORKDIR}")
  set_tests_properties(translucentshadow_raytracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# tests/rib/translucentglow_*.rib put a translucent sheet where a credit taken at the single
# point a shadow ray crosses it reads its glow wrongly: a disc that covers half the receiver's
# view, an opaque bar between a lit sheet and the receiver and a near point light behind a large
# sheet. Under gmanpathtracer and gmanraytracer the receiver reads each closed form. One add_test
# per renderer flag, each in a separate working directory. See tests/translucentglow_test.cpp.
if(GMAN_BUILD_PATHTRACER OR GMAN_BUILD_RAYTRACER)
  add_executable(gman_translucentglow translucentglow_test.cpp)
  target_link_libraries(gman_translucentglow PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_translucentglow gman_translucent gman_matte)
endif()

if(GMAN_BUILD_PATHTRACER)
  add_dependencies(gman_translucentglow gman_pathtracer)

  set(GMAN_TRANSLUCENTGLOW_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/translucentglow-run")
  file(MAKE_DIRECTORY "${GMAN_TRANSLUCENTGLOW_WORKDIR}")

  add_test(NAME translucentglow
    COMMAND gman_translucentglow $<TARGET_FILE:gman_cli> gmanpathtracer "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_TRANSLUCENTGLOW_WORKDIR}")
  set_tests_properties(translucentglow PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

if(GMAN_BUILD_RAYTRACER)
  add_dependencies(gman_translucentglow gman_raytracer)

  set(GMAN_TRANSLUCENTGLOW_RAYTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/translucentglow-raytracer-run")
  file(MAKE_DIRECTORY "${GMAN_TRANSLUCENTGLOW_RAYTRACER_WORKDIR}")

  # A receiver behind a translucent sheet reads the sheet's glow integrated over the sheet, within one
  # level of 51.00 behind the disc, 29.88 behind the bar and 61.99 behind the point light's sheet. The
  # disc reads 102.00 at gathersamples 0.
  add_test(NAME translucentglow_raytracer
    COMMAND gman_translucentglow $<TARGET_FILE:gman_cli> gmanraytracer "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_TRANSLUCENTGLOW_RAYTRACER_WORKDIR}")
  set_tests_properties(translucentglow_raytracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# tests/rib/translucent_area_sheet.rib puts a translucent sheet between a white matte
# receiver and a square area light. Under gmanraytracer the receiver reads the sheet's glow
# integrated over the sheet, and the receiver of translucent_area_bare.rib, which has the sheet
# removed, checks the emitter's form factor. translucent_area_umbra.rib holds a soft shadow that a
# sheet to one side fills: no dark ring stands around its umbra. See
# tests/translucentareashadow_test.cpp.
if(GMAN_BUILD_RAYTRACER)
  add_executable(gman_translucentareashadow translucentareashadow_test.cpp)
  target_link_libraries(gman_translucentareashadow PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_translucentareashadow gman_translucent gman_matte gman_raytracer)

  set(GMAN_TRANSLUCENTAREASHADOW_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/translucentareashadow-run")
  file(MAKE_DIRECTORY "${GMAN_TRANSLUCENTAREASHADOW_WORKDIR}")

  add_test(NAME translucentareashadow
    COMMAND gman_translucentareashadow $<TARGET_FILE:gman_cli> "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_TRANSLUCENTAREASHADOW_WORKDIR}")
  set_tests_properties(translucentareashadow PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# tests/rib/translucent_furnace.rib puts a white translucent sphere (Kd 0.4, Kt 0.6) in a
# dome light of intensity 0.5. Kd + Kt = 1, so under gmanpathtracer, and under gmanraytracer
# with the radiosity pass, the sphere equals the dome light. Under the pass
# translucent_furnace_half.rib, the sphere at Opacity 0.5, reads three quarters of it. See
# tests/translucentfurnace_test.cpp.
set(GMAN_TRANSLUCENTFURNACE_MODES "")
if(GMAN_BUILD_PATHTRACER)
  list(APPEND GMAN_TRANSLUCENTFURNACE_MODES gmanpathtracer)
endif()
if(GMAN_BUILD_RAYTRACER AND GMAN_BUILD_RADIOSITY)
  list(APPEND GMAN_TRANSLUCENTFURNACE_MODES radiosity)
endif()

if(GMAN_TRANSLUCENTFURNACE_MODES)
  add_executable(gman_translucentfurnace translucentfurnace_test.cpp)
  target_link_libraries(gman_translucentfurnace PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_translucentfurnace gman_translucent)
  if(GMAN_BUILD_PATHTRACER)
    add_dependencies(gman_translucentfurnace gman_pathtracer)
  endif()
  if(GMAN_BUILD_RAYTRACER AND GMAN_BUILD_RADIOSITY)
    add_dependencies(gman_translucentfurnace gman_raytracer gman_radiosity)
  endif()

  set(GMAN_TRANSLUCENTFURNACE_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/translucentfurnace-run")
  file(MAKE_DIRECTORY "${GMAN_TRANSLUCENTFURNACE_WORKDIR}")

  add_test(NAME translucentfurnace
    COMMAND gman_translucentfurnace $<TARGET_FILE:gman_cli> "${CMAKE_CURRENT_SOURCE_DIR}/rib"
                                    ${GMAN_TRANSLUCENTFURNACE_MODES}
    WORKING_DIRECTORY "${GMAN_TRANSLUCENTFURNACE_WORKDIR}")
  set_tests_properties(translucentfurnace PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# translucent's closure with plastic's highlight: Ks absent, 0, negative or NaN builds the
# Lambert and diffuse transmission lobes alone, and a positive Ks adds one GGX lobe last,
# of the fraction of Ks * specularcolor that fits in 1 minus the diffuse weights, at the alpha
# roughness maps to. The lobe weights sum to at most 1 per channel, and lobes 0 and 1, rhoD,
# tauD, shadowTransmittance and albedo equal the Ks 0 closure's. The plugin loads through
# GMANAttributes::setSurface. See tests/translucentsheen_test.cpp.
add_executable(gman_translucentsheen translucentsheen_test.cpp)
target_link_libraries(gman_translucentsheen PRIVATE gman)
add_dependencies(gman_translucentsheen gman_translucent)

set(GMAN_TRANSLUCENTSHEEN_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/translucentsheen-run")
file(MAKE_DIRECTORY "${GMAN_TRANSLUCENTSHEEN_WORKDIR}")

add_test(NAME translucentsheen COMMAND gman_translucentsheen
  WORKING_DIRECTORY "${GMAN_TRANSLUCENTSHEEN_WORKDIR}")
set_tests_properties(translucentsheen PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# tests/rib/translucent_sheen_front.rib lights a translucent square with plastic's highlight
# (Ks 0.5, roughness 0.2, specularcolor 1 0.5 0.25) by one distant light at cos theta 0.8.
# Under gmanraytracer and gmanpathtracer the centre of the square is the Lambert term scaled by
# 1 - tint * F plus the coat's tint * F times a unit GGX lobe's eval, and under gmanraytracer half
# that at Opacity 0.5 in tests/rib/translucent_sheen_half_opacity.rib. Under gmanraytracer the
# square at Ks 0 under a second light of infinite intensity at N.L 0, in
# tests/rib/translucent_sheen_ks0_grazing_light.rib, is its diffuse term alone. Each is within one
# 8-bit level. One add_test per renderer flag, each in a separate working directory. See
# tests/translucentsheenhighlight_test.cpp.
if(GMAN_BUILD_PATHTRACER OR GMAN_BUILD_RAYTRACER)
  add_executable(gman_translucentsheenhighlight translucentsheenhighlight_test.cpp)
  target_link_libraries(gman_translucentsheenhighlight PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_translucentsheenhighlight gman_translucent)
endif()

if(GMAN_BUILD_PATHTRACER)
  add_dependencies(gman_translucentsheenhighlight gman_pathtracer)

  set(GMAN_TRANSLUCENTSHEENHIGHLIGHT_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/translucentsheenhighlight-run")
  file(MAKE_DIRECTORY "${GMAN_TRANSLUCENTSHEENHIGHLIGHT_WORKDIR}")

  add_test(NAME translucentsheenhighlight
    COMMAND gman_translucentsheenhighlight $<TARGET_FILE:gman_cli> gmanpathtracer "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_TRANSLUCENTSHEENHIGHLIGHT_WORKDIR}")
  set_tests_properties(translucentsheenhighlight PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

if(GMAN_BUILD_RAYTRACER)
  add_dependencies(gman_translucentsheenhighlight gman_raytracer)

  set(GMAN_TRANSLUCENTSHEENHIGHLIGHT_RAYTRACER_WORKDIR
    "${CMAKE_CURRENT_BINARY_DIR}/translucentsheenhighlight-raytracer-run")
  file(MAKE_DIRECTORY "${GMAN_TRANSLUCENTSHEENHIGHLIGHT_RAYTRACER_WORKDIR}")

  add_test(NAME translucentsheenhighlight_raytracer
    COMMAND gman_translucentsheenhighlight $<TARGET_FILE:gman_cli> gmanraytracer "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_TRANSLUCENTSHEENHIGHLIGHT_RAYTRACER_WORKDIR}")
  set_tests_properties(translucentsheenhighlight_raytracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# tests/rib/translucent_sheen_furnace.rib puts a white translucent sphere (Kd 0.3, Kt 0.5,
# Ks 0.5) in a dome light of intensity 0.5. Under gmanpathtracer the closure reflects and
# transmits at most 1.001 times the light that arrives, so the centre of the sphere is at most the
# dome light plus one 8-bit level. It reads the solution of the radiance inside the sphere, as
# tests/rib/translucent_sheen_furnace_ks0.rib's sphere, the same at Ks 0, reads its own, each
# within one level. See tests/translucentsheenfurnace_test.cpp.
if(GMAN_BUILD_PATHTRACER)
  add_executable(gman_translucentsheenfurnace translucentsheenfurnace_test.cpp)
  target_link_libraries(gman_translucentsheenfurnace PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_translucentsheenfurnace gman_translucent gman_pathtracer)

  set(GMAN_TRANSLUCENTSHEENFURNACE_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/translucentsheenfurnace-run")
  file(MAKE_DIRECTORY "${GMAN_TRANSLUCENTSHEENFURNACE_WORKDIR}")

  add_test(NAME translucentsheenfurnace
    COMMAND gman_translucentsheenfurnace $<TARGET_FILE:gman_cli> "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_TRANSLUCENTSHEENFURNACE_WORKDIR}")
  set_tests_properties(translucentsheenfurnace PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# One scene of tests/rib, rendered through gman, against each image's golden. See
# tests/scenegolden_test.cpp. A registration names the scene file, its renderer and the images the
# scene writes. TEXTURES lists the committed pictures under rib/textures that the scene names, copied
# into the run directory at their repository-root-relative paths, and MADE lists the textures the
# scene makes. Each registration runs in a separate working directory.
add_executable(gman_scenegolden scenegolden_test.cpp)
target_link_libraries(gman_scenegolden PRIVATE TIFF::TIFF)
add_dependencies(gman_scenegolden gman_matte gman_paintedplastic gman_shinymetal gman_translucent)

function(gman_add_scene_golden_test name scene renderer)
  cmake_parse_arguments(PARSE_ARGV 3 SCENE "" "" "IMAGES;TEXTURES;MADE")
  set(test scenegolden_${name})
  set(workdir "${CMAKE_CURRENT_BINARY_DIR}/${test}-run")
  file(MAKE_DIRECTORY "${workdir}")
  foreach(texture IN LISTS SCENE_TEXTURES)
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/rib/textures/${texture}"
                   "${workdir}/tests/rib/textures/${texture}" COPYONLY)
  endforeach()

  add_test(NAME ${test}
    COMMAND gman_scenegolden $<TARGET_FILE:gman_cli> "${CMAKE_CURRENT_SOURCE_DIR}/rib" ${scene} ${renderer}
                             ${SCENE_IMAGES} -- ${SCENE_MADE}
    WORKING_DIRECTORY "${workdir}")
  set_tests_properties(${test} PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endfunction()

# Only the z-buffer draws a NuPatch.
add_dependencies(gman_scenegolden gman_zbuffer)
gman_add_scene_golden_test(nupatch_bicubic nupatch_bicubic.rib gmanzbuffer
  IMAGES nupatch_bicubic.tif)
gman_add_scene_golden_test(nupatch_rational nupatch_rational.rib gmanzbuffer
  IMAGES nupatch_rational.tif)

if(GMAN_BUILD_RAYTRACER)
  add_dependencies(gman_scenegolden gman_raytracer)
  gman_add_scene_golden_test(paintedplastic_maps paintedplastic_maps.rib gmanraytracer
    IMAGES paintedplastic_maps.tif
    TEXTURES diffuse_checker.tif normal_bumps.tif opacity_polka.tif)
  gman_add_scene_golden_test(texture_shared texture_shared.rib gmanraytracer
    IMAGES texture_shared.tif
    TEXTURES diffuse_checker.tif diffuse_stripes.tif)
  gman_add_scene_golden_test(shinymetal_env shinymetal_env.rib gmanraytracer
    IMAGES shinymetal_env.tif
    TEXTURES environment_latlong.tif
    MADE shinymetal_env.env)
  gman_add_scene_golden_test(texture_frames texture_frames.rib gmanraytracer
    IMAGES texture_frames_1.tif texture_frames_2.tif
    TEXTURES diffuse_checker.tif diffuse_stripes.tif
    MADE texture_frames.tex)
  gman_add_scene_golden_test(translucent_demo translucent_demo.rib gmanraytracer
    IMAGES translucent_demo.tif)
  gman_add_scene_golden_test(translucent_skirt translucent_skirt.rib gmanraytracer
    IMAGES translucent_skirt.tif)
  gman_add_scene_golden_test(tessellated_mesh tessellated_mesh.rib.gz gmanraytracer
    IMAGES tessellated_mesh.tif
    TEXTURES diffuse_checker.tif)
endif()

if(GMAN_BUILD_RAYTRACER AND GMAN_BUILD_RADIOSITY)
  add_dependencies(gman_scenegolden gman_radiosity)
  gman_add_scene_golden_test(tessellated_mesh_radiosity tessellated_mesh_radiosity.rib gmanraytracer
    IMAGES tessellated_mesh_radiosity.tif
    TEXTURES diffuse_checker.tif)
endif()

# tests/rib/pathtracer_denoise.rib under the path tracer logs the a-trous stage with the values
# the scene sets. See tests/pathtracerdenoisescene_test.cpp.
if(GMAN_BUILD_PATHTRACER)
  add_executable(gman_pathtracerdenoisescene pathtracerdenoisescene_test.cpp)
  add_dependencies(gman_pathtracerdenoisescene gman_pathtracer gman_matte)

  set(GMAN_PATHTRACERDENOISESCENE_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/pathtracerdenoisescene-run")
  file(MAKE_DIRECTORY "${GMAN_PATHTRACERDENOISESCENE_WORKDIR}")

  add_test(NAME pathtracerdenoisescene
    COMMAND gman_pathtracerdenoisescene $<TARGET_FILE:gman_cli>
                                        "${CMAKE_CURRENT_SOURCE_DIR}/rib/pathtracer_denoise.rib"
    WORKING_DIRECTORY "${GMAN_PATHTRACERDENOISESCENE_WORKDIR}")
  set_tests_properties(pathtracerdenoisescene PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# tests/rib/plasticcoat_*.rib put a white plastic sphere in a dome light of intensity 0.5. Under
# gmanpathtracer the coat of tint Ks reflects Ks * F of the light and scales the Lambert lobe beneath
# it by 1 - Ks * F, so the centre of the sphere lies within the bounds that those weights set. Option
# "pathtracer" "integer fresnel" is removed: a scene that sets it logs one warning and renders as the
# default sphere does. See tests/plasticcoat_test.cpp.
if(GMAN_BUILD_PATHTRACER)
  add_executable(gman_plasticcoat plasticcoat_test.cpp)
  target_link_libraries(gman_plasticcoat PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_plasticcoat gman_plastic gman_pathtracer)

  set(GMAN_PLASTICCOAT_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/plasticcoat-run")
  file(MAKE_DIRECTORY "${GMAN_PLASTICCOAT_WORKDIR}")

  add_test(NAME plasticcoat
    COMMAND gman_plasticcoat $<TARGET_FILE:gman_cli> "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_PLASTICCOAT_WORKDIR}")
  set_tests_properties(plasticcoat PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# tests/rib/coatcard.rib is a coat card: a Kd 0 plastic sphere of roughness 0 and eta 1.5 in a dome light of
# radiance 1, cropped to a strip along a radius. Under gmanpathtracer every pixel returns the exact dielectric
# Fresnel reflectance at its view angle times the dome light, and each patch of the strip has a mean within one
# 8-bit level of its closed-form target. See tests/coatcard_test.cpp.
if(GMAN_BUILD_PATHTRACER)
  add_executable(gman_coatcard coatcard_test.cpp)
  target_link_libraries(gman_coatcard PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_coatcard gman_plastic gman_pathtracer)

  set(GMAN_COATCARD_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/coatcard-run")
  file(MAKE_DIRECTORY "${GMAN_COATCARD_WORKDIR}")

  add_test(NAME coatcard
    COMMAND gman_coatcard $<TARGET_FILE:gman_cli> "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_COATCARD_WORKDIR}")
  set_tests_properties(coatcard PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# gman::PolygonColors::at answers empty, never reads past its values, when the spread is none, a
# constant has no value, or a face or point lies past the last value; an in-range lookup answers its
# value. See tests/polygoncolorsat_test.cpp.
add_executable(gman_polygoncolorsat polygoncolorsat_test.cpp)
target_link_libraries(gman_polygoncolorsat PRIVATE gman)

add_test(NAME polygoncolorsat COMMAND gman_polygoncolorsat)
set_tests_properties(polygoncolorsat PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# A primitive's own "Cs" and "Os" ride a GMANHit and its gman::SurfacePoint: hitSurfacePoint
# copies both, empty where the hit's are, and shade, albedo, bsdf and opacity read the point's
# colour when it is set and the appearance's otherwise. See tests/primitivecolorhit_test.cpp.
add_executable(gman_primitivecolorhit primitivecolorhit_test.cpp)
target_link_libraries(gman_primitivecolorhit PRIVATE gman gman_ray)

add_test(NAME primitivecolorhit COMMAND gman_primitivecolorhit)
set_tests_properties(primitivecolorhit PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# gman::hitSurfacePoint turns a hit's shading normal to agree with its facet. See tests/hitnormal_test.cpp.
add_executable(gman_hitnormal hitnormal_test.cpp)
target_link_libraries(gman_hitnormal PRIVATE gman gman_ray)

add_test(NAME hitnormal COMMAND gman_hitnormal)
set_tests_properties(hitnormal PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS unit)

# gman::polygonColors, the one definition of which "Cs" and "Os" a polygon request reads: a constant
# value is one colour, a uniform value one per face, a vertex or varying value one per point. An
# absent value spreads nothing; a facevarying value, or one whose length is not its class's count,
# spreads nothing and logs one warning per call. The warnings are read from a log file the test
# writes in its own working directory, which makes this an integration test. See
# tests/primitivecolorresolve_test.cpp.
add_executable(gman_primitivecolorresolve primitivecolorresolve_test.cpp)
target_link_libraries(gman_primitivecolorresolve PRIVATE gman)

set(GMAN_PRIMITIVECOLORRESOLVE_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/primitivecolorresolve-run")
file(MAKE_DIRECTORY "${GMAN_PRIMITIVECOLORRESOLVE_WORKDIR}")

add_test(NAME primitivecolorresolve COMMAND gman_primitivecolorresolve
  WORKING_DIRECTORY "${GMAN_PRIMITIVECOLORRESOLVE_WORKDIR}")
set_tests_properties(primitivecolorresolve PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# tests/rib/primitivecolor_{varying,vertex,uniform,constant,opacity,facevarying}.rib put a polygon
# request's own "Cs" or "Os" over a grey or white Color, lit head-on over a matte surface of Kd 1: each
# renderer shades each region of the square with its closed-form colour, a varying or vertex value
# blended across each face, a uniform value flat over each face and a constant value flat over the
# request. The facevarying fixture logs one warning and shades with the attribute's grey. One add_test
# per renderer, each in its own working directory; the radiosity run renders under gmanraytracer
# with --radiosity. See tests/primitivecolor_test.cpp.
add_executable(gman_primitivecolor primitivecolor_test.cpp)
target_link_libraries(gman_primitivecolor PRIVATE gman TIFF::TIFF)
add_dependencies(gman_primitivecolor gman_matte)

function(gman_add_primitivecolor_test renderer flag indirect)
  set(name primitivecolor_${renderer})
  set(workdir "${CMAKE_CURRENT_BINARY_DIR}/${name}-run")
  file(MAKE_DIRECTORY "${workdir}")

  add_test(NAME ${name}
    COMMAND gman_primitivecolor $<TARGET_FILE:gman_cli> ${flag} ${indirect}
                                "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${workdir}")
  set_tests_properties(${name} PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endfunction()

add_dependencies(gman_primitivecolor gman_zbuffer)
gman_add_primitivecolor_test(zbuffer gmanzbuffer none)

if(GMAN_BUILD_RAYTRACER)
  add_dependencies(gman_primitivecolor gman_raytracer)
  gman_add_primitivecolor_test(raytracer gmanraytracer none)
endif()

if(GMAN_BUILD_RAYTRACER AND GMAN_BUILD_RADIOSITY)
  add_dependencies(gman_primitivecolor gman_radiosity)
  gman_add_primitivecolor_test(radiosity gmanraytracer radiosity)
endif()

if(GMAN_BUILD_PATHTRACER)
  add_dependencies(gman_primitivecolor gman_pathtracer)
  gman_add_primitivecolor_test(pathtracer gmanpathtracer none)
endif()

# #120: plastic's highlight falls off smoothly toward the terminator. On a sphere framed on the
# terminator band (tests/rib/curved_highlight_sphere.rib), the 90th percentile over rows of the largest
# step between neighbouring pixels stays within a few levels, and on a smooth-normal mesh of that
# sphere (curved_highlight_mesh.rib) the 90th percentile over rows of the largest per-pixel departure
# from the sphere does too. The ray tracer and the path tracer each meet both bounds, and the diffuse
# pair under the ray tracer are controls. One add_test each, in its own working directory. See
# tests/terminatorfalloff_test.cpp and tests/facetsteps_test.cpp.
if(GMAN_BUILD_PATHTRACER OR GMAN_BUILD_RAYTRACER)
  add_executable(gman_terminatorfalloff terminatorfalloff_test.cpp)
  target_link_libraries(gman_terminatorfalloff PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_terminatorfalloff gman_plastic)

  add_executable(gman_facetsteps facetsteps_test.cpp)
  target_link_libraries(gman_facetsteps PRIVATE gman TIFF::TIFF)
  add_dependencies(gman_facetsteps gman_plastic)
endif()

function(gman_add_curved_test name executable flag)
  set(workdir "${CMAKE_CURRENT_BINARY_DIR}/${name}-run")
  file(MAKE_DIRECTORY "${workdir}")

  add_test(NAME ${name}
    COMMAND ${executable} $<TARGET_FILE:gman_cli> "${CMAKE_CURRENT_SOURCE_DIR}/rib" ${flag} ${ARGN}
    WORKING_DIRECTORY "${workdir}")
  set_tests_properties(${name} PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endfunction()

if(GMAN_BUILD_RAYTRACER)
  add_dependencies(gman_terminatorfalloff gman_raytracer)
  add_dependencies(gman_facetsteps gman_raytracer)

  # The 90th percentile over rows of the largest neighbour step on curved_highlight_sphere is at most 16
  # levels.
  gman_add_curved_test(terminatorfalloff_raytracer gman_terminatorfalloff gmanraytracer curved_highlight_sphere)

  gman_add_curved_test(terminatorfalloff_diffuse gman_terminatorfalloff gmanraytracer curved_diffuse_sphere)

  # The 90th percentile over rows of the largest per-pixel departure of curved_highlight_mesh from
  # curved_highlight_sphere is at most 16 levels.
  gman_add_curved_test(facetsteps_raytracer gman_facetsteps gmanraytracer
                       curved_highlight_sphere curved_highlight_mesh)

  gman_add_curved_test(facetsteps_diffuse gman_facetsteps gmanraytracer
                       curved_diffuse_sphere curved_diffuse_mesh)
endif()

if(GMAN_BUILD_PATHTRACER)
  add_dependencies(gman_terminatorfalloff gman_pathtracer)
  add_dependencies(gman_facetsteps gman_pathtracer)

  gman_add_curved_test(terminatorfalloff_pathtracer gman_terminatorfalloff gmanpathtracer curved_highlight_sphere)

  gman_add_curved_test(facetsteps_pathtracer gman_facetsteps gmanpathtracer
                       curved_highlight_sphere curved_highlight_mesh)
endif()

# GMANSurfaceEnv::transform, vtransform and ntransform against closed forms: the
# spaces "current", "camera", "world", "object" and "shader", the one-space and
# two-space forms, a converted normal's perpendicularity to its converted
# tangents, an unknown name and a space with no inverse. A hand-built
# environment, with no plugin and no file. See tests/shadingspaces_test.cpp.
add_executable(gman_shadingspaces shadingspaces_test.cpp)
target_link_libraries(gman_shadingspaces PRIVATE gman)

add_test(NAME shadingspaces COMMAND gman_shadingspaces)
set_tests_properties(shadingspaces PROPERTIES
  LABELS unit)

# Test-only surface shader that paints P, converted to the space its
# "string space" parameter names, as 0.5 + 0.5 * each coordinate under ambient light.
gman_add_plugin(gman_spacecolor spacecolor_test_plugin.cpp)
set_target_properties(gman_spacecolor PROPERTIES OUTPUT_NAME "spacecolor")

# Every primitive factory fills a primitive's object and shader spaces: the ray
# factory's ten requests, each face of a mesh sharing one object, and the
# z-buffer factory's polygon mesh and sphere, whose vertex colours are a function
# of their object-space location. A transform with no inverse leaves cameraToObject
# empty, and the one-argument appearanceOf leaves the spaces null. Each factory
# also carries the options' table of named coordinate systems. See
# tests/shadingspacesfactory_test.cpp.
add_executable(gman_shadingspacesfactory shadingspacesfactory_test.cpp)
target_link_libraries(gman_shadingspacesfactory PRIVATE gman gman_ray gman_raster gman_internal_headers)
add_dependencies(gman_shadingspacesfactory gman_spacecolor)

add_test(NAME shadingspacesfactory COMMAND gman_shadingspacesfactory)
set_tests_properties(shadingspacesfactory PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# A pattern in object space is fixed to the object under every renderer: a sphere
# at Rotate 0 and at Rotate 90 under an orbited camera renders as one image
# under "object" and as two under "world", and the centre pixel of one scene
# under "object", "shader", "world" and "current" matches its closed form. See
# tests/shadingspacesrender_test.cpp.
add_executable(gman_shadingspacesrender shadingspacesrender_test.cpp)
target_link_libraries(gman_shadingspacesrender PRIVATE TIFF::TIFF)
add_dependencies(gman_shadingspacesrender gman_spacecolor gman_zbuffer)

set(GMAN_SHADINGSPACESRENDER_ZBUFFER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/shadingspacesrender-zbuffer-run")
file(MAKE_DIRECTORY "${GMAN_SHADINGSPACESRENDER_ZBUFFER_WORKDIR}")

add_test(NAME shadingspacesrender_zbuffer
  COMMAND gman_shadingspacesrender $<TARGET_FILE:gman_cli> gmanzbuffer
  WORKING_DIRECTORY "${GMAN_SHADINGSPACESRENDER_ZBUFFER_WORKDIR}")
set_tests_properties(shadingspacesrender_zbuffer PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

if(GMAN_BUILD_RAYTRACER)
  add_dependencies(gman_shadingspacesrender gman_raytracer)

  set(GMAN_SHADINGSPACESRENDER_RAYTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/shadingspacesrender-raytracer-run")
  file(MAKE_DIRECTORY "${GMAN_SHADINGSPACESRENDER_RAYTRACER_WORKDIR}")

  add_test(NAME shadingspacesrender_raytracer
    COMMAND gman_shadingspacesrender $<TARGET_FILE:gman_cli> gmanraytracer
    WORKING_DIRECTORY "${GMAN_SHADINGSPACESRENDER_RAYTRACER_WORKDIR}")
  set_tests_properties(shadingspacesrender_raytracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

if(GMAN_BUILD_PATHTRACER)
  add_dependencies(gman_shadingspacesrender gman_pathtracer)

  set(GMAN_SHADINGSPACESRENDER_PATHTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/shadingspacesrender-pathtracer-run")
  file(MAKE_DIRECTORY "${GMAN_SHADINGSPACESRENDER_PATHTRACER_WORKDIR}")

  add_test(NAME shadingspacesrender_pathtracer
    COMMAND gman_shadingspacesrender $<TARGET_FILE:gman_cli> gmanpathtracer
    WORKING_DIRECTORY "${GMAN_SHADINGSPACESRENDER_PATHTRACER_WORKDIR}")
  set_tests_properties(shadingspacesrender_pathtracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# gman::CoordinateSystems binds a name to a matrix and its inverse in a new
# table, and GMANSurfaceEnv's transform, vtransform and ntransform convert points,
# vectors and normals to and from each named space against closed forms: the
# built-in spaces win over a table entry, an undeclared name throws RIE_BADTOKEN
# and a space with no inverse throws RIE_MATH. gman::shade and gman::albedo fill
# the env's table from Appearance::spaces. A hand-built environment, with no
# plugin and no file. See tests/coordinatesystems_test.cpp.
add_executable(gman_coordinatesystems coordinatesystems_test.cpp)
target_link_libraries(gman_coordinatesystems PRIVATE gman)

add_test(NAME coordinatesystems COMMAND gman_coordinatesystems)
set_tests_properties(coordinatesystems PROPERTIES
  LABELS unit)

# RiCoordinateSystem records the current transformation under a name in the
# options' table, which a block end leaves but FrameEnd and RiWorldEnd drop, and
# refuses a null, empty or built-in name with a warning. RiCoordSysTransform sets
# the transformation to a named matrix, "camera" or "world", and refuses a name
# nothing holds. Driven through a GMANRenderManImpl, once with no renderer and
# once with the z-buffer rendering a frame. Runs in a directory of its own. See
# tests/coordinatesystemrequests_test.cpp.
add_executable(gman_coordinatesystemrequests coordinatesystemrequests_test.cpp)
target_link_libraries(gman_coordinatesystemrequests PRIVATE gman gman_internal_headers)
add_dependencies(gman_coordinatesystemrequests gman_zbuffer)

set(GMAN_COORDINATESYSTEMREQUESTS_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/coordinatesystemrequests-run")
file(MAKE_DIRECTORY "${GMAN_COORDINATESYSTEMREQUESTS_WORKDIR}")

add_test(NAME coordinatesystemrequests
  COMMAND gman_coordinatesystemrequests
  WORKING_DIRECTORY "${GMAN_COORDINATESYSTEMREQUESTS_WORKDIR}")
set_tests_properties(coordinatesystemrequests PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# A scene names a coordinate system and a shader reads it, under every renderer:
# a sphere shaded in "marker" matches the closed form of its centre pixel, two
# spheres with "marker" redefined between them each take the definition current
# at their request, and a sphere placed with CoordSysTransform renders as the
# same sphere declared under the recorded transformation. See
# tests/coordinatesystemrender_test.cpp.
add_executable(gman_coordinatesystemrender coordinatesystemrender_test.cpp)
target_link_libraries(gman_coordinatesystemrender PRIVATE TIFF::TIFF)
add_dependencies(gman_coordinatesystemrender gman_spacecolor gman_zbuffer)

set(GMAN_COORDINATESYSTEMRENDER_ZBUFFER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/coordinatesystemrender-zbuffer-run")
file(MAKE_DIRECTORY "${GMAN_COORDINATESYSTEMRENDER_ZBUFFER_WORKDIR}")

add_test(NAME coordinatesystemrender_zbuffer
  COMMAND gman_coordinatesystemrender $<TARGET_FILE:gman_cli> gmanzbuffer
  WORKING_DIRECTORY "${GMAN_COORDINATESYSTEMRENDER_ZBUFFER_WORKDIR}")
set_tests_properties(coordinatesystemrender_zbuffer PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

if(GMAN_BUILD_RAYTRACER)
  add_dependencies(gman_coordinatesystemrender gman_raytracer)

  set(GMAN_COORDINATESYSTEMRENDER_RAYTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/coordinatesystemrender-raytracer-run")
  file(MAKE_DIRECTORY "${GMAN_COORDINATESYSTEMRENDER_RAYTRACER_WORKDIR}")

  add_test(NAME coordinatesystemrender_raytracer
    COMMAND gman_coordinatesystemrender $<TARGET_FILE:gman_cli> gmanraytracer
    WORKING_DIRECTORY "${GMAN_COORDINATESYSTEMRENDER_RAYTRACER_WORKDIR}")
  set_tests_properties(coordinatesystemrender_raytracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

if(GMAN_BUILD_PATHTRACER)
  add_dependencies(gman_coordinatesystemrender gman_pathtracer)

  set(GMAN_COORDINATESYSTEMRENDER_PATHTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/coordinatesystemrender-pathtracer-run")
  file(MAKE_DIRECTORY "${GMAN_COORDINATESYSTEMRENDER_PATHTRACER_WORKDIR}")

  add_test(NAME coordinatesystemrender_pathtracer
    COMMAND gman_coordinatesystemrender $<TARGET_FILE:gman_cli> gmanpathtracer
    WORKING_DIRECTORY "${GMAN_COORDINATESYSTEMRENDER_PATHTRACER_WORKDIR}")
  set_tests_properties(coordinatesystemrender_pathtracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# A scene with no Clipping request renders under the z-buffer as it does under
# "Clipping 0.5 50": the same pixels covered and the nearer surface in front,
# under both projections. See tests/defaultclipping_test.cpp.
add_executable(gman_defaultclipping defaultclipping_test.cpp)
target_link_libraries(gman_defaultclipping PRIVATE gman TIFF::TIFF)
add_dependencies(gman_defaultclipping gman_zbuffer gman_matte)

set(GMAN_DEFAULTCLIPPING_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/defaultclipping-run")
file(MAKE_DIRECTORY "${GMAN_DEFAULTCLIPPING_WORKDIR}")

add_test(NAME defaultclipping
  COMMAND gman_defaultclipping $<TARGET_FILE:gman_cli>
  WORKING_DIRECTORY "${GMAN_DEFAULTCLIPPING_WORKDIR}")
set_tests_properties(defaultclipping PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# A surface outside the frame or the crop paints nothing in it. See
# tests/frameedge_test.cpp.
add_executable(gman_frameedge frameedge_test.cpp)
target_link_libraries(gman_frameedge PRIVATE gman TIFF::TIFF)
add_dependencies(gman_frameedge gman_zbuffer gman_matte)

set(GMAN_FRAMEEDGE_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/frameedge-run")
file(MAKE_DIRECTORY "${GMAN_FRAMEEDGE_WORKDIR}")

add_test(NAME frameedge
  COMMAND gman_frameedge $<TARGET_FILE:gman_cli>
  WORKING_DIRECTORY "${GMAN_FRAMEEDGE_WORKDIR}")
set_tests_properties(frameedge PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# Every loader refuses a plugin built for another minor version of gman, or one
# that records no version, and loads one built for another patch. otherminor's
# minor is this one with a 0 appended, which begins with this one's digits. See
# tests/pluginversion_test.cpp.
set(GMAN_OTHERMINOR_BUILT_FOR "gman ${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}0.0")
set(GMAN_OTHERPATCH_BUILT_FOR "gman ${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}.999")

gman_add_plugin(gman_otherminor otherversion_test_plugin.cpp)
target_link_libraries(gman_otherminor PRIVATE gman_ray)
target_compile_definitions(gman_otherminor PRIVATE "PLUGIN_BUILT_FOR=\"${GMAN_OTHERMINOR_BUILT_FOR}\"")
set_target_properties(gman_otherminor PROPERTIES OUTPUT_NAME "otherminor")

gman_add_plugin(gman_otherpatch otherversion_test_plugin.cpp)
target_link_libraries(gman_otherpatch PRIVATE gman_ray)
target_compile_definitions(gman_otherpatch PRIVATE "PLUGIN_BUILT_FOR=\"${GMAN_OTHERPATCH_BUILT_FOR}\"")
set_target_properties(gman_otherpatch PROPERTIES OUTPUT_NAME "otherpatch")

gman_add_plugin(gman_nullversion otherversion_test_plugin.cpp)
target_link_libraries(gman_nullversion PRIVATE gman_ray)
target_compile_definitions(gman_nullversion PRIVATE PLUGIN_BUILT_FOR=nullptr)
set_target_properties(gman_nullversion PROPERTIES OUTPUT_NAME "nullversion")

gman_add_plugin(gman_unversioned unversioned_test_plugin.cpp)
set_target_properties(gman_unversioned PROPERTIES OUTPUT_NAME "unversioned")

add_executable(gman_pluginversion pluginversion_test.cpp)
target_link_libraries(gman_pluginversion PRIVATE gman gman_ray gman_internal_headers)
target_compile_definitions(gman_pluginversion PRIVATE "OTHERMINOR_BUILT_FOR=\"${GMAN_OTHERMINOR_BUILT_FOR}\"")
add_dependencies(gman_pluginversion gman_otherminor gman_otherpatch gman_nullversion gman_unversioned)

set(GMAN_PLUGINVERSION_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/pluginversion-run")
file(MAKE_DIRECTORY "${GMAN_PLUGINVERSION_WORKDIR}")

add_test(NAME pluginversion
  COMMAND gman_pluginversion
  WORKING_DIRECTORY "${GMAN_PLUGINVERSION_WORKDIR}")
set_tests_properties(pluginversion PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# Under the z-buffer every sample shows what stands at its own centre. See
# tests/samplecentres_test.cpp.
add_executable(gman_samplecentres samplecentres_test.cpp)
target_link_libraries(gman_samplecentres PRIVATE gman TIFF::TIFF)
add_dependencies(gman_samplecentres gman_zbuffer gman_matte)

set(GMAN_SAMPLECENTRES_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/samplecentres-run")
file(MAKE_DIRECTORY "${GMAN_SAMPLECENTRES_WORKDIR}")

add_test(NAME samplecentres
  COMMAND gman_samplecentres $<TARGET_FILE:gman_cli>
  WORKING_DIRECTORY "${GMAN_SAMPLECENTRES_WORKDIR}")
set_tests_properties(samplecentres PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

# tests/rib/coatlimb.rib lights a plastic sphere of Kd 0 by one point light, so every pixel is the
# coat alone, pi * I / r^2 * cos(theta_i) * tint * F(wo . h) * g. Under gmanraytracer every lit
# pixel reads that closed form at its centre, and under gmanpathtracer the mean over the limb's
# pixels reads it averaged over their area, within 5%.
# One add_test per renderer flag, each in a separate working directory. See
# tests/coatlimb_test.cpp.
if(GMAN_BUILD_PATHTRACER OR GMAN_BUILD_RAYTRACER)
  add_executable(gman_coatlimb coatlimb_test.cpp)
  target_link_libraries(gman_coatlimb PRIVATE TIFF::TIFF)
  add_dependencies(gman_coatlimb gman_plastic)
endif()

if(GMAN_BUILD_PATHTRACER)
  add_dependencies(gman_coatlimb gman_pathtracer)

  set(GMAN_COATLIMB_PATHTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/coatlimb-pathtracer-run")
  file(MAKE_DIRECTORY "${GMAN_COATLIMB_PATHTRACER_WORKDIR}")

  add_test(NAME coatlimb_pathtracer
    COMMAND gman_coatlimb $<TARGET_FILE:gman_cli> gmanpathtracer "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_COATLIMB_PATHTRACER_WORKDIR}")
  set_tests_properties(coatlimb_pathtracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

if(GMAN_BUILD_RAYTRACER)
  add_dependencies(gman_coatlimb gman_raytracer)

  set(GMAN_COATLIMB_RAYTRACER_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/coatlimb-raytracer-run")
  file(MAKE_DIRECTORY "${GMAN_COATLIMB_RAYTRACER_WORKDIR}")

  add_test(NAME coatlimb_raytracer
    COMMAND gman_coatlimb $<TARGET_FILE:gman_cli> gmanraytracer "${CMAKE_CURRENT_SOURCE_DIR}/rib"
    WORKING_DIRECTORY "${GMAN_COATLIMB_RAYTRACER_WORKDIR}")
  set_tests_properties(coatlimb_raytracer PROPERTIES
    ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
    LABELS integration)
endif()

# The z-buffer shows what stands behind glass and lights a mirror. See
# tests/zbufferglassmirror_test.cpp.
add_executable(gman_zbufferglassmirror zbufferglassmirror_test.cpp)
target_link_libraries(gman_zbufferglassmirror PRIVATE gman TIFF::TIFF)
add_dependencies(gman_zbufferglassmirror gman_zbuffer gman_glass gman_mirror gman_matte)

set(GMAN_ZBUFFERGLASSMIRROR_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/zbufferglassmirror-run")
file(MAKE_DIRECTORY "${GMAN_ZBUFFERGLASSMIRROR_WORKDIR}")

add_test(NAME zbufferglassmirror
  COMMAND gman_zbufferglassmirror $<TARGET_FILE:gman_cli>
                                  "${CMAKE_CURRENT_SOURCE_DIR}/rib"
  WORKING_DIRECTORY "${GMAN_ZBUFFERGLASSMIRROR_WORKDIR}")
set_tests_properties(zbufferglassmirror PROPERTIES
  ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR};DYLD_LIBRARY_PATH=${CMAKE_BINARY_DIR}"
  LABELS integration)

if(GMAN_BUILD_RAYTRACER AND GMAN_BUILD_RADIOSITY)
  add_executable(gman_scenefiles scenefiles_test.cpp)
  add_dependencies(gman_scenefiles gman_zbuffer gman_raytracer gman_radiosity gman_matte gman_paintedplastic)

  set(GMAN_SCENEFILES_WORKDIR "${CMAKE_CURRENT_BINARY_DIR}/scenefiles-run")
  file(MAKE_DIRECTORY "${GMAN_SCENEFILES_WORKDIR}")

  add_test(NAME scenefiles
    COMMAND gman_scenefiles $<TARGET_FILE:gman_cli>
    WORKING_DIRECTORY "${GMAN_SCENEFILES_WORKDIR}")
  set_tests_properties(scenefiles PROPERTIES
    ENVIRONMENT "${GMAN_PHASE2_ENV}"
    LABELS integration)
endif()

# A developer's GMAN_RADIOSITY must not change a result: every test above runs with it unset,
# and a test that wants it sets it in process.
get_directory_property(GMAN_REGISTERED_TESTS TESTS)
set_property(TEST ${GMAN_REGISTERED_TESTS} APPEND PROPERTY ENVIRONMENT_MODIFICATION GMAN_RADIOSITY=unset:)

# One flat 120 s timeout covers every test. It ends a hung test or a test on a
# slow runner and is no performance budget: a test that outgrows its target is
# shrunk, never given a longer limit. A test registered after these two
# statements gets no timeout, so they follow the last registration.
get_property(GMAN_TIMED_TESTS DIRECTORY PROPERTY TESTS)
set_tests_properties(${GMAN_TIMED_TESTS} PROPERTIES TIMEOUT 120)
