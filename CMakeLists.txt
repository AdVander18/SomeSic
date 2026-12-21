cmake_minimum_required(VERSION 3.21)

project(SomeSic VERSION 0.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Qt6 REQUIRED COMPONENTS Quick Concurrent Multimedia Network Sql)
if(NOT ANDROID)
    find_package(Qt6 REQUIRED COMPONENTS Widgets)
endif()

qt_standard_project_setup(REQUIRES 6.5)

include(FetchContent)

# TagLib is built statically for both Windows and Android.
# The release tarball includes its bundled utfcpp dependency.
set(BUILD_SHARED_LIBS OFF CACHE BOOL "Build TagLib statically" FORCE)
set(BUILD_TESTING OFF CACHE BOOL "Do not build tests" FORCE)
set(BUILD_EXAMPLES OFF CACHE BOOL "Do not build examples" FORCE)
set(BUILD_BINDINGS OFF CACHE BOOL "Do not build language bindings" FORCE)
set(WITH_ZLIB OFF CACHE BOOL "Do not require zlib" FORCE)
set(WITH_APE OFF CACHE BOOL "Only MP3, FLAC and M4A are needed" FORCE)
set(WITH_ASF OFF CACHE BOOL "Only MP3, FLAC and M4A are needed" FORCE)
set(WITH_DSF OFF CACHE BOOL "Only MP3, FLAC and M4A are needed" FORCE)
set(WITH_MATROSKA OFF CACHE BOOL "Only MP3, FLAC and M4A are needed" FORCE)
set(WITH_MOD OFF CACHE BOOL "Only MP3, FLAC and M4A are needed" FORCE)
set(WITH_MP4 ON CACHE BOOL "Required for M4A support" FORCE)
set(WITH_RIFF OFF CACHE BOOL "Only MP3, FLAC and M4A are needed" FORCE)
set(WITH_SHORTEN OFF CACHE BOOL "Only MP3, FLAC and M4A are needed" FORCE)
set(WITH_TRUEAUDIO OFF CACHE BOOL "Only MP3, FLAC and M4A are needed" FORCE)
set(WITH_VORBIS ON CACHE BOOL "Required for FLAC support" FORCE)

FetchContent_Declare(taglib
    URL https://github.com/taglib/taglib/releases/download/v2.3.2/taglib-2.3.2.tar.gz
    URL_HASH SHA256=3ca2d8afaa7f1cf7f6ed10e511ebc368bfacd6dcaa3dbfa690b89e502e8963dc
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
FetchContent_MakeAvailable(taglib)

# Android: Qt ships the OpenSSL TLS backend plugin, but not the OpenSSL
# libraries themselves. Without them every HTTPS request fails at runtime with
# "TLS initialization failed" (SoundCloud/VK API). Bundle OpenSSL via KDAB's
# android_openssl scripts (pinned commit; provides libssl/libcrypto for Qt 6.5+).
if(ANDROID)
    FetchContent_Declare(android_openssl
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        URL https://github.com/KDAB/android_openssl/archive/b71f1470962019bd89534a2919f5925f93bc5779.zip
    )
    FetchContent_MakeAvailable(android_openssl)
    include(${android_openssl_SOURCE_DIR}/android_openssl.cmake)
endif()

qt_add_executable(appSomeSic
    main.cpp
    downloadmanager.cpp
    downloadmanager.h
    listeningstats.cpp
    listeningstats.h
    musiclibrary.cpp
    musiclibrary.h
    playlistmanager.cpp
    playlistmanager.h
    songmodel.cpp
    songmodel.h
    player.cpp
    player.h
    soundcloudclient.cpp
    soundcloudclient.h
    spotifyclient.cpp
    spotifyclient.h
    vkclient.cpp
    vkclient.h
)

# soundcloudclient.* уже входит в qt_add_executable выше; повторять его
# в SOURCES QML-модуля не нужно (иначе файл компилируется дважды).
qt_add_qml_module(appSomeSic
    URI SomeSic
    VERSION 1.0
    QML_FILES
        Main.qml
    RESOURCES
        appicon.png
)

# AOT-компиляция Main.qml упирается в лимит секций PE-объекта MinGW.
# Байткод компилируется в тот же qmlcache, но не создаёт огромный C++-файл.
set_target_properties(appSomeSic PROPERTIES
    QT_QMLCACHEGEN_ARGUMENTS "--only-bytecode"
)

if(ANDROID)
    target_sources(appSomeSic PRIVATE
        android/AndroidManifest.xml
        android/src/org/somesic/SafScanner.java
        android/src/org/somesic/SafWriter.java
        android/src/org/somesic/SomeSicActivity.java
        android/src/org/somesic/PlaybackService.java
        android/src/org/somesic/VkLoginActivity.java
    )
    set_property(TARGET appSomeSic APPEND PROPERTY QT_ANDROID_PACKAGE_SOURCE_DIR
                 ${CMAKE_CURRENT_SOURCE_DIR}/android)
endif()

if(WIN32)
    target_sources(appSomeSic PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/appicon.rc)
endif()

# TagLib's in-tree headers are spread across its source subdirectories
# (the installed package flattens them).
target_include_directories(appSomeSic PRIVATE
    ${taglib_SOURCE_DIR}
    ${taglib_SOURCE_DIR}/taglib
    ${taglib_SOURCE_DIR}/taglib/toolkit
    ${taglib_SOURCE_DIR}/taglib/mpeg
    ${taglib_SOURCE_DIR}/taglib/mpeg/id3v1
    ${taglib_SOURCE_DIR}/taglib/mpeg/id3v2
    ${taglib_SOURCE_DIR}/taglib/mpeg/id3v2/frames
    ${taglib_SOURCE_DIR}/taglib/ogg
    ${taglib_SOURCE_DIR}/taglib/ogg/flac
    ${taglib_SOURCE_DIR}/taglib/ogg/vorbis
    ${taglib_SOURCE_DIR}/taglib/ogg/speex
    ${taglib_SOURCE_DIR}/taglib/ogg/opus
    ${taglib_SOURCE_DIR}/taglib/flac
    ${taglib_SOURCE_DIR}/taglib/mp4
    ${taglib_BINARY_DIR}
)

target_link_libraries(appSomeSic PRIVATE
    Qt6::Quick
    Qt6::Concurrent
    Qt6::Multimedia
    Qt6::Network
    Qt6::Sql
    tag
)

if(NOT ANDROID)
    target_link_libraries(appSomeSic PRIVATE Qt6::Widgets)
endif()

if(ANDROID)
    add_android_openssl_libraries(appSomeSic)
endif()

if(WIN32)
    # Слушатель системных уведомлений о смене устройства вывода (COM).
    target_link_libraries(appSomeSic PRIVATE ole32)
endif()

if(MSVC)
    target_compile_options(appSomeSic PRIVATE /utf-8)
endif()

set_target_properties(appSomeSic PROPERTIES
    MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
    MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}
    MACOSX_BUNDLE TRUE
    WIN32_EXECUTABLE TRUE
    QT_ANDROID_PACKAGE_NAME "org.somesic"
    QT_ANDROID_VERSION_CODE 1
    QT_ANDROID_VERSION_NAME "${PROJECT_VERSION}"
)

install(TARGETS appSomeSic
    BUNDLE DESTINATION .
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

