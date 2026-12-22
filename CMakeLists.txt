cmake_minimum_required(VERSION 3.21)
project(SnapTrans VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 6.8 REQUIRED COMPONENTS Widgets Network Concurrent)

# lw.PPOCR.C：纯 C 的 PP-OCRv6 推理运行时（共享库）+ 随程序分发的 Tiny/Small/Medium 模型
set(LWPPOCR_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/lwppocr)
set(SNAPTRANS_OCR_MODELS_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/models)

function(snaptrans_deploy_ocr_models target)
    foreach(variant tiny small medium)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                    "${SNAPTRANS_OCR_MODELS_ROOT}/ppocrv6-${variant}"
                    "$<TARGET_FILE_DIR:${target}>/models/ppocrv6-${variant}")
    endforeach()
endfunction()

set(SNAPTRANS_SOURCES
    src/main.cpp
    src/appcontroller.cpp
    src/appsettings.cpp
    src/hotkeys.cpp
    src/captureoverlay.cpp
    src/pinwindow.cpp
    src/ocr.cpp
    src/translator.cpp
    src/localserver.cpp
    src/resultpanel.cpp
    src/settingsdialog.cpp
    src/systemoptions.cpp
    src/texttranslatedialog.cpp
    src/ocrtoolwindow.cpp
    src/uistyle.cpp
    src/desktopsprite.cpp
)
set(SNAPTRANS_HEADERS
    src/appcontroller.h
    src/appsettings.h
    src/hotkeys.h
    src/captureoverlay.h
    src/pinwindow.h
    src/ocr.h
    src/translator.h
    src/localserver.h
    src/resultpanel.h
    src/settingsdialog.h
    src/systemoptions.h
    src/texttranslatedialog.h
    src/ocrtoolwindow.h
    src/uistyle.h
    src/desktopsprite.h
)

add_executable(SnapTrans WIN32 ${SNAPTRANS_SOURCES} ${SNAPTRANS_HEADERS})
# 工具栏下拉箭头等小图标（由截图工具栏 QSS 引用）
qt_add_resources(SnapTrans "snaptrans_icons"
    PREFIX "/icons"
    BASE "resources/icons"
    FILES
        resources/icons/chevron-down.png
        resources/icons/chevron-down@2x.png)
target_include_directories(SnapTrans PRIVATE ${LWPPOCR_DIR}/include)
target_link_libraries(SnapTrans PRIVATE
    Qt6::Widgets Qt6::Network Qt6::Concurrent dwmapi
    ${LWPPOCR_DIR}/lib/lw_ppocr_c.lib)
target_compile_definitions(SnapTrans PRIVATE LW_PPOCR_C_SHARED)
target_compile_options(SnapTrans PRIVATE /permissive- /utf-8 /Zc:__cplusplus)

# 运行目录补齐 lw_ppocr_c.dll 与 PP-OCRv6 模型（build 目录可直接运行/自测）
add_custom_command(TARGET SnapTrans POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${LWPPOCR_DIR}/bin/lw_ppocr_c.dll" "$<TARGET_FILE_DIR:SnapTrans>/lw_ppocr_c.dll"
    COMMENT "Deploy lw.PPOCR.C runtime")
snaptrans_deploy_ocr_models(SnapTrans)

# 控制台自测程序：验证 OCR + 翻译链路
add_executable(selftest selftest/selftest.cpp
    src/ocr.cpp src/translator.cpp src/localserver.cpp src/appsettings.cpp)
target_include_directories(selftest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR} ${LWPPOCR_DIR}/include)
target_link_libraries(selftest PRIVATE
    Qt6::Gui Qt6::Network Qt6::Concurrent
    ${LWPPOCR_DIR}/lib/lw_ppocr_c.lib)
target_compile_definitions(selftest PRIVATE LW_PPOCR_C_SHARED)
target_compile_options(selftest PRIVATE /permissive- /utf-8 /Zc:__cplusplus)
add_custom_command(TARGET selftest POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${LWPPOCR_DIR}/bin/lw_ppocr_c.dll" "$<TARGET_FILE_DIR:selftest>/lw_ppocr_c.dll"
    COMMENT "Deploy lw.PPOCR.C runtime for selftest")
snaptrans_deploy_ocr_models(selftest)

# OCR 实验台（仅开发用，旧的 Windows.Media.Ocr 对比工具，不部署）
add_executable(ocrlab selftest/ocrlab.cpp)
target_link_libraries(ocrlab PRIVATE Qt6::Gui WindowsApp)
target_compile_options(ocrlab PRIVATE /permissive- /utf-8 /Zc:__cplusplus)
