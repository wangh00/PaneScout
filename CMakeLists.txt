cmake_minimum_required(VERSION 3.24)
project(Wclar VERSION 1.0.2 LANGUAGES CXX RC)
include(resources/locales/catalog.cmake)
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
    src/operations/archive.cpp
    src/operations/rename.cpp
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
    "${CMAKE_CURRENT_SOURCE_DIR}/resources/icons/Wclar.ico;${CMAKE_CURRENT_SOURCE_DIR}/resources/update-key.bin;${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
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
target_link_libraries(Wclar PRIVATE winsqlite3 propsys comctl32 shell32 shlwapi ole32 uuid uxtheme windowscodecs runtimeobject gdiplus dwmapi winhttp bcrypt crypt32)
install(TARGETS Wclar RUNTIME DESTINATION .)
