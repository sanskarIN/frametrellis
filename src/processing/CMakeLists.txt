# SPDX-License-Identifier: GPL-3.0-or-later
find_package(Threads REQUIRED)
add_library(ft_processing STATIC
    color.cpp color.h
    interval_index.cpp interval_index.h
    shot_model.cpp shot_model.h
    hdr.cpp hdr.h
    cube_lut.cpp cube_lut.h
    motion.cpp motion.h
    viewport_snapshot.h
    stabilization.cpp stabilization.h
    warp.cpp warp.h
    linear_image_validation.h render_graph.cpp render_graph.h
    audio_resample.cpp audio_resample.h
    audio_stream.cpp audio_stream.h audio_kernel.h
    scopes.cpp scopes.h
    frame_mapping.cpp frame_mapping.h
    pcm_ring.cpp pcm_ring.h
)
target_include_directories(ft_processing PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(ft_processing PRIVATE ft_compile_options Threads::Threads)

# Opt-in research tool; intentionally not installed as a stable application feature.
add_executable(frametrellis_stabilize_rgb EXCLUDE_FROM_ALL
    "${PROJECT_SOURCE_DIR}/tools/frametrellis_stabilize_rgb.cpp")
target_link_libraries(frametrellis_stabilize_rgb PRIVATE ft_processing ft_compile_options)

add_executable(frametrellis_resample_pcm EXCLUDE_FROM_ALL
    "${PROJECT_SOURCE_DIR}/tools/frametrellis_resample_pcm.cpp")
target_link_libraries(frametrellis_resample_pcm PRIVATE ft_processing ft_compile_options)

add_executable(frametrellis_scope_rgb EXCLUDE_FROM_ALL
    "${PROJECT_SOURCE_DIR}/tools/frametrellis_scope_rgb.cpp")
target_link_libraries(frametrellis_scope_rgb PRIVATE ft_processing ft_compile_options)
