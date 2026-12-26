cmake_minimum_required(VERSION 3.24)
project(Wclar VERSION 1.0.5 LANGUAGES C CXX RC)
include(resources/locales/catalog.cmake)
include(FetchContent)
function(remote_libraries)
    if("$ENV{WCLAR_REMOTE_CACHE_HIT}" STREQUAL "true")
        include("${CMAKE_CURRENT_BINARY_DIR}/remote-targets.cmake")
        add_library(CURL::libssh2 ALIAS libssh2_static)
        return()
    endif()
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    if(CMAKE_C_COMPILER_ID STREQUAL "MSVC")
        string(REPLACE "/O2" "/O1 /Oi" CMAKE_C_FLAGS_RELEASE "${CMAKE_C_FLAGS_RELEASE}")
        string(REPLACE "/Ob2" "/Ob1" CMAKE_C_FLAGS_RELEASE "${CMAKE_C_FLAGS_RELEASE}")
        string(APPEND CMAKE_C_FLAGS_RELEASE " /GL /Gy /Gw")
    endif()
    set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
    set(CMAKE_POLICY_DEFAULT_CMP0091 NEW)
    set(BUILD_SHARED_LIBS OFF)
    set(BUILD_TESTING OFF)
    set(BUILD_EXAMPLES OFF)
    set(CRYPTO_BACKEND WinCNG CACHE STRING "")
    set(ENABLE_ECDSA_WINCNG ON)
    FetchContent_Populate(ssh
        URL https://libssh2.org/download/libssh2-1.11.1.tar.gz
        URL_HASH SHA256=d9ec76cbe34db98eec3539fe2c899d26b0c837cb3eb466a56b0f109cabf658f7)
    add_subdirectory("${ssh_SOURCE_DIR}" "${ssh_BINARY_DIR}" EXCLUDE_FROM_ALL)
    set(LIBSSH2_INCLUDE_DIR "${ssh_SOURCE_DIR}/include")
    set(LIBSSH2_LIBRARY libssh2_static)
    set(CURL_USE_SCHANNEL ON)
    set(CURL_STATIC_CRT ON)
    set(CURL_DISABLE_INSTALL ON)
    set(BUILD_CURL_EXE OFF)
    set(BUILD_LIBCURL_DOCS OFF)
    set(ENABLE_CURL_MANUAL OFF)
    set(CURL_USE_LIBPSL OFF)
    set(CURL_ZLIB OFF CACHE STRING "")
    set(CURL_ZSTD OFF CACHE STRING "")
    set(CURL_BROTLI OFF CACHE STRING "")
    set(USE_NGHTTP2 OFF)
    set(USE_LIBIDN2 OFF)
    set(ENABLE_UNIX_SOCKETS OFF)
    foreach(feature
            DICT FILE GOPHER IMAP IPFS LDAP LDAPS MQTT POP3 RTSP SMB SMTP TELNET TFTP WEBSOCKETS
            ALTSVC BINDLOCAL COOKIES DOH GETOPTIONS HEADERS_API HSTS MIME NETRC
            PROGRESS_METER SHUFFLE_DNS VERBOSE_STRINGS)
        set(CURL_DISABLE_${feature} ON)
    endforeach()
    FetchContent_Populate(curl
        URL https://curl.se/download/curl-8.24.0.tar.xz
        URL_HASH SHA256=fc2186817a3966cc99567da5d7284bcd5ed0538d654a634f666ebeeeebe4b174)
    add_subdirectory("${curl_SOURCE_DIR}" "${curl_BINARY_DIR}" EXCLUDE_FROM_ALL)
    configure_file("${ssh_SOURCE_DIR}/COPYING" "${CMAKE_CURRENT_BINARY_DIR}/libssh2-license.txt" COPYONLY)
    configure_file("${curl_SOURCE_DIR}/COPYING" "${CMAKE_CURRENT_BINARY_DIR}/curl-license.txt" COPYONLY)
    if(DEFINED ENV{WCLAR_REMOTE_CACHE_HIT})
        export(TARGETS libcurl_static libssh2_static FILE "${CMAKE_CURRENT_BINARY_DIR}/remote-targets.cmake")
    endif()
endfunction()
remote_libraries()
set(query_sources
    src/filesystem/directory.cpp
    src/search/query.cpp
)
set(speed_sources
    src/ui/window.cpp
    src/ui/glass.cpp
    src/ui/computer.cpp
    src/ui/icons.cpp
    src/ui/views.cpp
    src/operations/analysis.cpp
    src/operations/folder_sizes.cpp
    src/operations/size_tree.cpp
    src/search/index.cpp
    src/search/ntfs.cpp
)
set(compact_sources
    src/filesystem/remote.cpp
    src/ui/connections.cpp
    src/app/language.cpp
    src/app/main.cpp
    src/app/update.cpp
    src/app/workspace.cpp
    src/ui/explorer.cpp
    src/ui/metadata.cpp
    src/ui/drag.cpp
    src/ui/navigation.cpp
    src/ui/commands.cpp
    src/ui/menu.cpp
    src/ui/shell_menu.cpp
    src/ui/search.cpp
    src/ui/tools.cpp
    src/ui/space.cpp
    src/operations/archivers.cpp
    src/operations/transfer.cpp
    src/operations/remote_transfer.cpp
    src/operations/archive.cpp
    src/operations/rename.cpp
    src/operations/file_actions.cpp
    src/preview/preview.cpp
)
add_executable(Wclar WIN32
    ${query_sources}
    ${speed_sources}
    ${compact_sources}
    resources/app.rc
    resources/app.manifest
)
set_source_files_properties(resources/app.rc PROPERTIES OBJECT_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/resources/icons/Wclar.ico;${CMAKE_CURRENT_SOURCE_DIR}/resources/update-key.bin;${CMAKE_CURRENT_SOURCE_DIR}/resources/mandarin.bin;${CMAKE_CURRENT_SOURCE_DIR}/resources/unicode-license.txt;${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
set_source_files_properties(src/app/update.cpp PROPERTIES COMPILE_DEFINITIONS "WCLAR_VERSION=L\"${PROJECT_VERSION}\"")
target_compile_features(Wclar PRIVATE cxx_std_20)
target_include_directories(Wclar PRIVATE src resources "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_definitions(Wclar PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
target_compile_definitions(Wclar PRIVATE
    "$<$<COMPILE_LANGUAGE:CXX>:NTDDI_VERSION=NTDDI_WIN10_RS1>"
    "$<$<COMPILE_LANGUAGE:RC>:WCLAR_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}>"
    "$<$<COMPILE_LANGUAGE:RC>:WCLAR_VERSION_MINOR=${PROJECT_VERSION_MINOR}>"
    "$<$<COMPILE_LANGUAGE:RC>:WCLAR_VERSION_PATCH=${PROJECT_VERSION_PATCH}>"
)
target_compile_options(Wclar PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/utf-8;/W4;/permissive-;/EHsc;/Zc:__cplusplus>")
if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    string(REPLACE "/O2" "" CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE}")
    string(REPLACE "/Ob2" "" CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE}")
    # Keep query matching and result ranking at their measured speed settings.
    set_property(SOURCE ${query_sources} APPEND PROPERTY COMPILE_OPTIONS "$<$<CONFIG:Release>:/O2;/Ob2>")
    set_property(SOURCE ${speed_sources} APPEND PROPERTY COMPILE_OPTIONS "$<$<CONFIG:Release>:/O2;/GL;/Gw>")
    set_property(SOURCE ${compact_sources} APPEND PROPERTY COMPILE_OPTIONS "$<$<CONFIG:Release>:/O1;/GL;/Gw;/Ob1>")
    target_link_options(Wclar PRIVATE "$<$<CONFIG:Release>:/LTCG;/OPT:REF;/OPT:ICF,5>")
endif()
set_property(TARGET Wclar PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
target_link_libraries(Wclar PRIVATE libcurl_static xmllite winsqlite3 propsys comctl32 shell32 shlwapi ole32 uuid uxtheme windowscodecs runtimeobject gdiplus dwmapi winhttp bcrypt crypt32)
install(TARGETS Wclar RUNTIME DESTINATION .)
