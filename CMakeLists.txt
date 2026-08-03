cmake_minimum_required(VERSION 3.21)
project(ymm4-openfx-sample LANGUAGES CXX)

if(POLICY CMP0177)
    cmake_policy(SET CMP0177 NEW)  # install() の DESTINATION パスを正規化する
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(BUNDLE_NAME "ymm4-sample")

add_library(ymm4_sample MODULE src/ymm4_sample.cpp)
target_include_directories(ymm4_sample PRIVATE "${CMAKE_SOURCE_DIR}/external/openfx/include")

# OFXバイナリはOSを問わず拡張子 .ofx である必要がある
set_target_properties(ymm4_sample PROPERTIES
    OUTPUT_NAME "${BUNDLE_NAME}"
    PREFIX ""
    SUFFIX ".ofx")

if(MSVC)
    target_compile_options(ymm4_sample PRIVATE /W4 /utf-8)
    # 日本語ラベルをUTF-8のまま埋め込む（YMM4/OFXの文字列はUTF-8）
    target_compile_definitions(ymm4_sample PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

# ---- .ofx.bundle 構造の組み立て -------------------------------------------
# OFXの仕様上、バイナリは <名前>.ofx.bundle/Contents/Win64/<名前>.ofx に置く

set(BUNDLE_DIR "${CMAKE_BINARY_DIR}/bundle/${BUNDLE_NAME}.ofx.bundle")
set(BUNDLE_BIN_DIR "${BUNDLE_DIR}/Contents/Win64")

configure_file("${CMAKE_SOURCE_DIR}/packaging/Info.plist.in"
               "${CMAKE_BINARY_DIR}/Info.plist" @ONLY)

add_custom_command(TARGET ymm4_sample POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${BUNDLE_BIN_DIR}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:ymm4_sample>" "${BUNDLE_BIN_DIR}/"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_BINARY_DIR}/Info.plist" "${BUNDLE_DIR}/Contents/Info.plist"
    COMMENT "Assembling ${BUNDLE_NAME}.ofx.bundle")

# ---- インストール ----------------------------------------------------------
# cmake --install build   （C:\Program Files\... へ入れる場合は管理者権限が必要）

if(NOT DEFINED OFX_PLUGIN_DIR)
    # 32bit側 (Common Files (x86)) を掴まないよう CommonProgramW6432 を優先する
    if(DEFINED ENV{CommonProgramW6432})
        set(OFX_PLUGIN_DIR "$ENV{CommonProgramW6432}/OFX/Plugins")
    else()
        set(OFX_PLUGIN_DIR "$ENV{CommonProgramFiles}/OFX/Plugins")
    endif()
endif()

install(DIRECTORY "${BUNDLE_DIR}" DESTINATION "${OFX_PLUGIN_DIR}")
