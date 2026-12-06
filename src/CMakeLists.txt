# SPDX-License-Identifier: GPL-3.0-or-later
add_subdirectory(core)
add_subdirectory(processing)
add_subdirectory(timeline)
add_subdirectory(project)
add_subdirectory(editing)
add_subdirectory(rendering)

if(FT_BUILD_ENGINE)
    add_subdirectory(engine)
    add_subdirectory(media)
    add_subdirectory(playback)
endif()

if(FT_BUILD_APP)
    add_subdirectory(ui)
    add_subdirectory(app)
endif()
