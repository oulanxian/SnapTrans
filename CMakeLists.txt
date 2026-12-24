cmake_minimum_required(VERSION 3.21)
project(SnapTrans VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

if(APPLE AND DEFINED ENV{GITHUB_ACTIONS})
    # Surface macOS compiler errors as CI annotations (logs need auth).
    set(CMAKE_C_COMPILER_LAUNCHER /bin/sh ${CMAKE_CURRENT_SOURCE_DIR}/ci/annotate-compiler.sh)
    set(CMAKE_CXX_COMPILER_LAUNCHER /bin/sh ${CMAKE_CURRENT_SOURCE_DIR}/ci/annotate-compiler.sh)
    set(CMAKE_C_LINKER_LAUNCHER /bin/sh ${CMAKE_CURRENT_SOURCE_DIR}/ci/annotate-compiler.sh)
    set(CMAKE_CXX_LINKER_LAUNCHER /bin/sh ${CMAKE_CURRENT_SOURCE_DIR}/ci/annotate-compiler.sh)
endif()

# 本地下限 6.4（便于 Linux/macOS 开发验证）；CI 使用 Qt 6.8.3。
find_package(Qt6 6.4 REQUIRED COMPONENTS Widgets Network Concurrent PrintSupport)

option(SNAPTRANS_BUILD_SELFTEST "Build console selftest" ON)
option(SNAPTRANS_BUILD_OCRLAB "Build ocrlab experiment (Windows only)" OFF)

include(GNUInstallDirs)

# lw.PPOCR.C：纯 C 的 PP-OCRv6 推理运行时，源码已 vendor 进 third_party/lwppocr
# （上游 v1.4.0，MIT），三端统一静态链接，不再依赖 Windows 预编译 DLL。
set(LWPPOCR_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/lwppocr)
if(MSVC)
    # Windows CI selftest: OCR returned ok with zero detected lines while
    # Linux detected the same image. Disable lwppocr experimental AVX2 /
    # fixed-point-resize fast paths under MSVC until upstream fixes them;
    # the portable kernels are slower but correct.
    set(LW_EXPERIMENTAL_AVX2_FAST_PATH OFF CACHE BOOL "" FORCE)
    set(LW_AVX2_FMA_CONV3X3_DISPATCH OFF CACHE BOOL "" FORCE)
    set(LW_EXPERIMENTAL_DET_FIXED_POINT_RESIZE OFF CACHE BOOL "" FORCE)
    set(LW_EXPERIMENTAL_CLS_FIXED_POINT_RESIZE OFF CACHE BOOL "" FORCE)
    set(LW_EXPERIMENTAL_ADAPTIVE_REC_BUDGET OFF CACHE BOOL "" FORCE)
    set(LW_EXPERIMENTAL_PERSISTENT_LINE_POOL OFF CACHE BOOL "" FORCE)
    set(LW_EXPERIMENTAL_PARALLEL_CROP_PHASE OFF CACHE BOOL "" FORCE)
endif()
set(SNAPTRANS_OCR_MODELS_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/models)
set(SNAPTRANS_HAS_OCR_RUNTIME ON)
add_subdirectory(third_party/lwppocr)

# quirc：二维码解码（ISC），源码 vendor 在 third_party/quirc，静态链接。
add_subdirectory(third_party/quirc)

# Linux/X11 自动滚动注入需要 libXtst（长截图）；缺失时自动滚动降级为手动。
set(SNAPTRANS_HAVE_XTEST OFF)
if(UNIX AND NOT APPLE)
    find_package(X11 QUIET)
    find_path(SNAPTRANS_XTEST_INCLUDE_DIR X11/extensions/XTest.h)
    if((TARGET X11::Xtst OR X11_Xtst_LIB) AND SNAPTRANS_XTEST_INCLUDE_DIR)
        set(SNAPTRANS_HAVE_XTEST ON)
    endif()
endif()

function(snaptrans_deploy_ocr_models target)
    foreach(variant tiny small medium)
        if(EXISTS "${SNAPTRANS_OCR_MODELS_ROOT}/ppocrv6-${variant}")
            add_custom_command(TARGET ${target} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_directory
                        "${SNAPTRANS_OCR_MODELS_ROOT}/ppocrv6-${variant}"
                        "$<TARGET_FILE_DIR:${target}>/models/ppocrv6-${variant}")
        endif()
    endforeach()
endfunction()

function(snaptrans_common_options target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /permissive- /utf-8 /Zc:__cplusplus)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra)
    endif()
    if(EXISTS "${LWPPOCR_DIR}/include")
        target_include_directories(${target} PRIVATE ${LWPPOCR_DIR}/include)
    endif()
    target_link_libraries(${target} PRIVATE lw_ppocr_c quirc)
    if(SNAPTRANS_HAVE_XTEST)
        target_compile_definitions(${target} PRIVATE SNAPTRANS_HAVE_XTEST)
        if(TARGET X11::Xtst)
            target_link_libraries(${target} PRIVATE X11::Xtst)
        else()
            target_link_libraries(${target} PRIVATE ${X11_Xtst_LIB})
        endif()
    endif()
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
    src/longcapture.cpp
    src/qrdecode.cpp
    src/colorpicker.cpp
    src/capturehistory.cpp
    src/ocrlayout.cpp
    src/glossary.cpp
    src/vocabstore.cpp
    src/vocabui.cpp
    src/syncmerge.cpp
    src/webdavclient.cpp
    src/cloudsync.cpp
    src/gifrecorder.cpp
    src/crashlog.cpp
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
    src/longcapture.h
    src/qrdecode.h
    src/colorpicker.h
    src/capturehistory.h
    src/ocrlayout.h
    src/glossary.h
    src/vocabstore.h
    src/vocabui.h
    src/syncmerge.h
    src/webdavclient.h
    src/cloudsync.h
    src/gifrecorder.h
    src/crashlog.h
)

# ---- 精灵与应用图标资源 ----
# 二进制图片以 base64 文本存放在 assets/*.b64（便于经 GitHub API 推送），
# 构建时用 Python 解码到 build/generated；无 Python 时降级为代码绘制图标。
find_package(Python3 COMPONENTS Interpreter QUIET)
set(SNAPTRANS_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${SNAPTRANS_GEN_DIR}/icons" "${SNAPTRANS_GEN_DIR}/sprite")
set(SNAPTRANS_APP_ICONS "")
set(SNAPTRANS_SPRITE_PNG "")
# 解码 base64 资产：优先 Python3；缺失或解码失败时回退 certutil(Windows) /
# base64(Unix)，保证无 Python 的构建环境也能内嵌精灵图与应用图标。
find_program(SNAPTRANS_CERTUTIL_EXE certutil)
find_program(SNAPTRANS_BASE64_EXE base64)
foreach(_asset sprite-idle app-16 app-24 app-32 app-48 app-64 app-128 app-256)
    if(_asset STREQUAL "sprite-idle")
        set(_out "${SNAPTRANS_GEN_DIR}/sprite/sprite-idle.png")
    else()
        set(_out "${SNAPTRANS_GEN_DIR}/icons/${_asset}.png")
    endif()
    set(_src "${CMAKE_CURRENT_SOURCE_DIR}/assets/${_asset}.png.b64")
    set(_decoded FALSE)
    if(Python3_Interpreter_FOUND)
        execute_process(
            COMMAND "${Python3_EXECUTABLE}" -c
                "import base64,sys; open(sys.argv[2],'wb').write(base64.b64decode(open(sys.argv[1]).read()))"
                "${_src}" "${_out}" RESULT_VARIABLE _r)
        if(_r EQUAL 0 AND EXISTS "${_out}")
            set(_decoded TRUE)
        endif()
    endif()
    if(NOT _decoded AND WIN32 AND SNAPTRANS_CERTUTIL_EXE)
        execute_process(COMMAND "${SNAPTRANS_CERTUTIL_EXE}" -decode "${_src}" "${_out}"
                        RESULT_VARIABLE _r)
        if(_r EQUAL 0 AND EXISTS "${_out}")
            set(_decoded TRUE)
        endif()
    endif()
    if(NOT _decoded AND SNAPTRANS_BASE64_EXE)
        execute_process(COMMAND "${SNAPTRANS_BASE64_EXE}" -d "${_src}"
                        OUTPUT_FILE "${_out}" RESULT_VARIABLE _r)
        if(_r EQUAL 0 AND EXISTS "${_out}")
            set(_decoded TRUE)
        endif()
    endif()
    if(_decoded)
        if(_asset STREQUAL "sprite-idle")
            set(SNAPTRANS_SPRITE_PNG "${_out}")
        else()
            list(APPEND SNAPTRANS_APP_ICONS "${_out}")
        endif()
    else()
        file(REMOVE "${_out}")
        message(WARNING "SnapTrans: failed to decode assets/${_asset}.png.b64 "
                        "(tried Python3 / certutil / base64)")
    endif()
endforeach()
if(SNAPTRANS_APP_ICONS AND Python3_Interpreter_FOUND)
    execute_process(COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/packaging/make_icons.py" ico
        "${SNAPTRANS_GEN_DIR}/icons/app.ico" ${SNAPTRANS_APP_ICONS})
    execute_process(COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/packaging/make_icons.py" icns
        "${SNAPTRANS_GEN_DIR}/icons/app.icns" ${SNAPTRANS_APP_ICONS})
endif()
if(NOT SNAPTRANS_SPRITE_PNG)
    message(WARNING "SnapTrans: sprite image missing; "
                    "desktop sprite falls back to code drawing")
endif()

set(SNAPTRANS_EXTRA_SOURCES "")
if(WIN32 AND EXISTS "${SNAPTRANS_GEN_DIR}/icons/app.ico")
    set(_rc "${CMAKE_CURRENT_BINARY_DIR}/snaptrans.rc")
    file(WRITE "${_rc}" "IDI_ICON1 ICON \"${SNAPTRANS_GEN_DIR}/icons/app.ico\"\n")
    list(APPEND SNAPTRANS_EXTRA_SOURCES "${_rc}")
endif()
if(APPLE AND EXISTS "${SNAPTRANS_GEN_DIR}/icons/app.icns")
    list(APPEND SNAPTRANS_EXTRA_SOURCES "${SNAPTRANS_GEN_DIR}/icons/app.icns")
    set_source_files_properties("${SNAPTRANS_GEN_DIR}/icons/app.icns"
        PROPERTIES MACOSX_PACKAGE_LOCATION "Resources")
endif()

if(WIN32)
    add_executable(SnapTrans WIN32 ${SNAPTRANS_SOURCES} ${SNAPTRANS_HEADERS}
                   ${SNAPTRANS_EXTRA_SOURCES})
elseif(APPLE)
    add_executable(SnapTrans MACOSX_BUNDLE ${SNAPTRANS_SOURCES} ${SNAPTRANS_HEADERS}
                   ${SNAPTRANS_EXTRA_SOURCES})
    set_target_properties(SnapTrans PROPERTIES
        MACOSX_BUNDLE_BUNDLE_NAME "SnapTrans"
        MACOSX_BUNDLE_GUI_IDENTIFIER "com.snaptrans.app"
        MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}")
    if(EXISTS "${SNAPTRANS_GEN_DIR}/icons/app.icns")
        set_target_properties(SnapTrans PROPERTIES MACOSX_BUNDLE_ICON_FILE "app.icns")
    endif()
else()
    add_executable(SnapTrans ${SNAPTRANS_SOURCES} ${SNAPTRANS_HEADERS}
                   ${SNAPTRANS_EXTRA_SOURCES})
endif()

qt_add_resources(SnapTrans "snaptrans_icons"
    PREFIX "/icons"
    BASE "resources/icons"
    FILES
        resources/icons/chevron-down.png
        resources/icons/chevron-down@2x.png)
if(SNAPTRANS_APP_ICONS)
    qt_add_resources(SnapTrans "snaptrans_app_icons"
        PREFIX "/icons"
        BASE "${SNAPTRANS_GEN_DIR}/icons"
        FILES ${SNAPTRANS_APP_ICONS})
endif()
if(SNAPTRANS_SPRITE_PNG)
    qt_add_resources(SnapTrans "snaptrans_sprite"
        PREFIX "/sprite"
        BASE "${SNAPTRANS_GEN_DIR}/sprite"
        FILES "${SNAPTRANS_SPRITE_PNG}")
endif()

target_link_libraries(SnapTrans PRIVATE Qt6::Widgets Qt6::Network Qt6::Concurrent Qt6::PrintSupport)
if(WIN32)
    target_link_libraries(SnapTrans PRIVATE dwmapi uiautomationcore)
    # Qt6Core 的 interface 会对 WIN32_EXECUTABLE 自动链接 entrypoint；
    # Qt6::EntryPoint 仅在 EntryPointPrivate 包被加载过的 Qt 布局中存在。
    if(TARGET Qt6::EntryPoint)
        target_link_libraries(SnapTrans PRIVATE Qt6::EntryPoint)
    endif()
elseif(APPLE)
    # Carbon：全局热键；ApplicationServices：长截图自动滚动的 CGEvent 注入
    target_link_libraries(SnapTrans PRIVATE "-framework Carbon" "-framework ApplicationServices")
elseif(UNIX)
    find_package(X11 REQUIRED)
    target_link_libraries(SnapTrans PRIVATE X11::X11)
endif()
snaptrans_common_options(SnapTrans)
snaptrans_deploy_ocr_models(SnapTrans)

# 控制台自测程序：验证配置/OCR/翻译链路（隔离配置，不动真实密钥）
if(SNAPTRANS_BUILD_SELFTEST)
    add_executable(selftest selftest/selftest.cpp
        src/ocr.cpp src/translator.cpp src/localserver.cpp src/appsettings.cpp
        src/longcapture.cpp src/qrdecode.cpp src/colorpicker.cpp
        src/capturehistory.cpp src/ocrlayout.cpp src/glossary.cpp
        src/vocabstore.cpp src/vocabui.cpp src/syncmerge.cpp
        src/webdavclient.cpp src/cloudsync.cpp src/uistyle.cpp)
    target_include_directories(selftest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    # Widgets：长截图/取色器是 QWidget 类，selftest 测拼接/解码也要能链接
    target_link_libraries(selftest PRIVATE Qt6::Widgets Qt6::Gui Qt6::Network Qt6::Concurrent)
    if(APPLE)
        target_link_libraries(selftest PRIVATE "-framework ApplicationServices")
    endif()
    snaptrans_common_options(selftest)
    snaptrans_deploy_ocr_models(selftest)
endif()

# OCR 实验台（仅 Windows 开发用，默认不构建）
if(SNAPTRANS_BUILD_OCRLAB)
    if(WIN32)
        add_executable(ocrlab selftest/ocrlab.cpp)
        target_link_libraries(ocrlab PRIVATE Qt6::Gui WindowsApp)
        if(MSVC)
            target_compile_options(ocrlab PRIVATE /permissive- /utf-8 /Zc:__cplusplus)
        endif()
    else()
        message(WARNING "SnapTrans: ocrlab is Windows-only, skipped on this platform")
    endif()
endif()

# ---------------------------------------------------------------- 安装/部署
if(WIN32)
    set(SNAPTRANS_INSTALL_DATA_DIR ".")
elseif(APPLE)
    set(SNAPTRANS_INSTALL_DATA_DIR "SnapTrans.app/Contents/Resources")
else()
    set(SNAPTRANS_INSTALL_DATA_DIR "${CMAKE_INSTALL_DATADIR}/snaptrans")
endif()

install(TARGETS SnapTrans
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
    BUNDLE DESTINATION ".")

# OCR 模型
foreach(variant tiny small medium)
    if(EXISTS "${SNAPTRANS_OCR_MODELS_ROOT}/ppocrv6-${variant}")
        install(DIRECTORY "${SNAPTRANS_OCR_MODELS_ROOT}/ppocrv6-${variant}"
                DESTINATION "${SNAPTRANS_INSTALL_DATA_DIR}/models")
    endif()
endforeach()


# Qt 内置对话框中文翻译（文件对话框等）：从 Qt 安装目录取 qt_zh_CN.qm
get_target_property(_qt_qmake Qt6::qmake IMPORTED_LOCATION)
if(_qt_qmake)
    execute_process(COMMAND "${_qt_qmake}" -query QT_INSTALL_TRANSLATIONS
                    OUTPUT_VARIABLE _qt_translations_dir
                    OUTPUT_STRIP_TRAILING_WHITESPACE)
    foreach(_qm qt_zh_CN.qm qtbase_zh_CN.qm)
        if(EXISTS "${_qt_translations_dir}/${_qm}")
            install(FILES "${_qt_translations_dir}/${_qm}"
                    DESTINATION "${SNAPTRANS_INSTALL_DATA_DIR}/translations")
        endif()
    endforeach()
endif()

# Linux desktop 文件 + hicolor 图标
if(UNIX AND NOT APPLE)
    set(_desktop "${CMAKE_CURRENT_BINARY_DIR}/snaptrans.desktop")
    file(WRITE "${_desktop}"
"[Desktop Entry]
Type=Application
Name=SnapTrans
Comment=截图 / OCR / 翻译
Exec=SnapTrans
Icon=snaptrans
Terminal=false
Categories=Utility;
")
    install(FILES "${_desktop}"
            DESTINATION "${CMAKE_INSTALL_DATADIR}/applications")
    foreach(_icon ${SNAPTRANS_APP_ICONS})
        get_filename_component(_name "${_icon}" NAME_WE) # app-<size>
        string(REGEX REPLACE "^app-" "" _size "${_name}")
        if(_size MATCHES "^[0-9]+$")
            install(FILES "${_icon}"
                    DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/${_size}x${_size}/apps"
                    RENAME "snaptrans.png")
        endif()
    endforeach()
endif()

# Qt 运行时部署（Windows/macOS：DLL/插件/TLS 等随包）
if((WIN32 OR APPLE) AND COMMAND qt_generate_deploy_app_script)
    qt_generate_deploy_app_script(
        TARGET SnapTrans
        OUTPUT_SCRIPT _deploy_script
        NO_UNSUPPORTED_PLATFORM_ERROR)
    install(SCRIPT "${_deploy_script}")
endif()

# MSVC 运行库
if(MSVC)
    set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION "${CMAKE_INSTALL_BINDIR}")
    include(InstallRequiredSystemLibraries)
endif()
