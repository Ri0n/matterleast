# SPDX-License-Identifier: MIT
qt_add_executable(matterleast-mobile main.cpp)
qt_add_qml_module(matterleast-mobile
    URI MatterLeast.Mobile
    VERSION 1.0
    RESOURCE_PREFIX /qt/qml
    QML_FILES Main.qml MessageBubble.qml BubblePreview.qml)
target_link_libraries(matterleast-mobile PRIVATE
    matterleast-core Qt6::Gui Qt6::Qml Qt6::Quick Qt6::QuickControls2)
set_target_properties(matterleast-mobile PROPERTIES
    AUTOUIC OFF
    QT_ANDROID_MIN_SDK_VERSION 28
    QT_ANDROID_PACKAGE_NAME "io.github.ri0n.matterleast")
