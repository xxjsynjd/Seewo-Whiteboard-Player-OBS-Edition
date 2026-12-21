cmake_minimum_required(VERSION 3.20)
project(obs-hht-source VERSION 1.2.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

option(HHT_BUILD_PLUGIN "构建 OBS 插件（需要 libobs 开发包）" ON)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

find_package(Threads REQUIRED)
find_package(ZLIB REQUIRED)
find_package(Freetype QUIET)

set(HHT_CORE src/hht_core.cpp src/png_decode.cpp src/deck.cpp src/enbx_anim.cpp src/net_source.cpp)

# ───────────── 独立 CLI：离线把 .hht 转成 PNG（不需要 libobs） ─────────────
add_executable(hht_render src/hht_cli.cpp ${HHT_CORE})
target_include_directories(hht_render PRIVATE src)
target_link_libraries(hht_render PRIVATE ZLIB::ZLIB)
if(FREETYPE_FOUND)
    target_compile_definitions(hht_render PRIVATE HHT_HAVE_FREETYPE)
    target_include_directories(hht_render PRIVATE ${FREETYPE_INCLUDE_DIRS})
    target_link_libraries(hht_render PRIVATE ${FREETYPE_LIBRARIES})
else()
    message(WARNING "未找到 FreeType：hht_render 将跳过文字层（图片与笔迹正常）")
endif()

# ───────────── OBS 插件 ─────────────
if(HHT_BUILD_PLUGIN)
    find_package(libobs REQUIRED)

    add_library(obs-hht-source MODULE src/obs_hht_source.cpp src/obs_net_source.cpp ${HHT_CORE})
    target_include_directories(obs-hht-source PRIVATE src)

    if(TARGET OBS::libobs)
        target_link_libraries(obs-hht-source PRIVATE OBS::libobs)
    else()
        target_include_directories(obs-hht-source PRIVATE ${LIBOBS_INCLUDE_DIR})
        target_link_libraries(obs-hht-source PRIVATE ${LIBOBS_LIBRARIES})
    endif()

    target_link_libraries(obs-hht-source PRIVATE ZLIB::ZLIB)

    if(FREETYPE_FOUND)
        target_compile_definitions(obs-hht-source PRIVATE HHT_HAVE_FREETYPE)
        target_include_directories(obs-hht-source PRIVATE ${FREETYPE_INCLUDE_DIRS})
        target_link_libraries(obs-hht-source PRIVATE ${FREETYPE_LIBRARIES})
    endif()

    if(WIN32)
        set_target_properties(obs-hht-source PROPERTIES PREFIX "")
    endif()

    include(GNUInstallDirs)
    install(TARGETS obs-hht-source
            LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}/obs-plugins"
            RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")

    message(STATUS "插件目标: obs-hht-source（输出为 libobs-hht-source.so / obs-hht-source.dll）")
endif()
