# SPDX-License-Identifier: GPL-3.0-or-later
# Reentrant project replacement must invalidate file imports and folder scans.
ft_add_test(tst_media_controller_generations SOURCES tst_media_controller_generations.cpp
    LIBS ft_ui LABELS gui)
set_tests_properties(tst_media_controller_generations PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software"
    TIMEOUT 60)

ft_add_test(tst_gui SOURCES tst_gui.cpp LIBS ft_ui ft_uiplugin ft_test_fixtures LABELS gui)
target_compile_definitions(tst_gui PRIVATE FT_RENDER_HELPER="$<TARGET_FILE:frametrellis-render>")
add_dependencies(tst_gui frametrellis-render)
set_tests_properties(tst_gui PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;SDL_AUDIODRIVER=dummy;QT_LOGGING_RULES=ft.*.info=false;QT_FORCE_STDERR_LOGGING=1"
    TIMEOUT 300)

# Startup recovery opens its own real modal QML window. Keep its focus and
# app-wide settings out of the shared-window keyboard and mouse suite.
ft_add_test(tst_startup_recovery SOURCES tst_startup_recovery.cpp
    LIBS ft_ui ft_uiplugin LABELS gui)
target_compile_definitions(tst_startup_recovery PRIVATE FT_RENDER_HELPER="$<TARGET_FILE:frametrellis-render>")
add_dependencies(tst_startup_recovery frametrellis-render)
set_tests_properties(tst_startup_recovery PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;SDL_AUDIODRIVER=dummy;QT_LOGGING_RULES=ft.*.info=false;QT_FORCE_STDERR_LOGGING=1"
    TIMEOUT 60)

ft_add_test(tst_subtitle_controller SOURCES tst_subtitle_controller.cpp
    LIBS ft_ui ft_uiplugin ft_test_fixtures LABELS gui)
set_tests_properties(tst_subtitle_controller PROPERTIES TIMEOUT 60)

# Regression: large timeline updates must not invalidate unchanged clip delegates.
ft_add_test(tst_timeline_model SOURCES tst_timeline_model.cpp LIBS ft_ui LABELS gui)
set_tests_properties(tst_timeline_model PROPERTIES TIMEOUT 60)

# A detached FrameView or an uninitialized Qt Quick scene graph must not be dereferenced.
ft_add_test(tst_frame_view SOURCES tst_frame_view.cpp LIBS ft_ui LABELS gui)
set_tests_properties(tst_frame_view PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software"
    TIMEOUT 30)

# Dynamic image-provider requests must not grow decoder allocations without bound.
ft_add_test(tst_thumbnail_request SOURCES tst_thumbnail_request.cpp LIBS ft_ui LABELS gui)
set_tests_properties(tst_thumbnail_request PROPERTIES TIMEOUT 30)

# Manual version history preserves the original file and opens restored work unsaved.
ft_add_test(tst_checkpoint_controller SOURCES tst_checkpoint_controller.cpp LIBS ft_ui LABELS gui)
set_tests_properties(tst_checkpoint_controller PROPERTIES TIMEOUT 60)

# A recovered unsaved edit must survive another crash before the user saves it.
ft_add_test(tst_recovery SOURCES tst_recovery.cpp LIBS ft_ui LABELS gui)
set_tests_properties(tst_recovery PROPERTIES TIMEOUT 60)

# Protect unsaved timeline edits before starting a potentially long export.
ft_add_test(tst_export_autosave SOURCES tst_export_autosave.cpp
    LIBS ft_ui ft_test_fixtures LABELS gui)
target_compile_definitions(tst_export_autosave PRIVATE
    FT_RENDER_HELPER="$<TARGET_FILE:frametrellis-render>"
    FT_CANCEL_RENDER_HELPER="$<TARGET_FILE:ft_render_cancel_fixture>")
add_dependencies(tst_export_autosave frametrellis-render ft_render_cancel_fixture)
set_tests_properties(tst_export_autosave PROPERTIES TIMEOUT 120)

# Portable copy operations run on immutable snapshots in a worker.
ft_add_test(tst_project_bundle_controller SOURCES tst_project_bundle_controller.cpp
    LIBS ft_ui LABELS gui)
set_tests_properties(tst_project_bundle_controller PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software"
    TIMEOUT 60)
