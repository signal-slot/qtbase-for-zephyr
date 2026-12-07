# Copyright (C) 2025 The Qt Company Ltd.
# SPDX-License-Identifier: BSD-3-Clause

#####################################################################
## QZephyrIntegrationPlugin Plugin:
#####################################################################

qt_internal_add_plugin(QZephyrIntegrationPlugin
    OUTPUT_NAME qzephyr
    PLUGIN_TYPE platforms
    DEFAULT_IF ${QT_QPA_DEFAULT_PLATFORM} MATCHES zephyr
    STATIC
    SOURCES
        main.cpp
        qzephyrintegration.cpp qzephyrintegration.h
        qzephyrscreen.cpp qzephyrscreen.h
        qzephyrwindow.cpp qzephyrwindow.h
        qzephyrbackingstore.cpp qzephyrbackingstore.h
    LIBRARIES
        Qt::Core
        Qt::CorePrivate
        Qt::Gui
        Qt::GuiPrivate
)

# OpenGL ES 2.0 through the on-target EGL (YakoGL on the AM62P).  Only
# when Stage 1 was configured with an EGL + GLES2 provider
# (build-qt-zephyr-am62p.sh); the Cortex-M7 raster build leaves this out
# so libqzephyr.a carries no egl*/gl* references there.
qt_internal_extend_target(QZephyrIntegrationPlugin CONDITION QT_FEATURE_egl AND QT_FEATURE_opengl
    SOURCES
        qzephyrglcontext.cpp qzephyrglcontext.h
    DEFINES
        QZEPHYR_WITH_EGL
    LIBRARIES
        EGL::EGL
)

# Zephyr specific libraries and includes
if(ZEPHYR_BASE)
    target_include_directories(QZephyrIntegrationPlugin PRIVATE
        ${ZEPHYR_BASE}/include
    )
endif()
