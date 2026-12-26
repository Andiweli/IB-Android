cmake_minimum_required(VERSION 3.22)
project(ibl C CXX ASM)
add_library(ibl SHARED main.cpp loader.cpp patches.cpp script.cpp pad.cpp eh.cpp objc.cpp apple.cpp foundation.cpp ui.cpp sys.cpp sys2.cpp sys3.cpp gl.cpp pvrtc.cpp dxt.cpp etc.cpp tex.cpp audio.cpp import.cpp packs.cpp lowmem.cpp arch.S)
target_compile_options(ibl PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-std=c++17 -fno-exceptions -fno-rtti -Wall -Wno-unused-function -Wno-unused-variable -Wno-unused-lambda-capture -Wno-format-security -O2>)
# iOS code treats r9 as scratch, Android keeps it: our code never holds anything in r9
if(ANDROID_ABI STREQUAL "armeabi-v7a")
  target_compile_options(ibl PRIVATE -ffixed-r9 -marm)
endif()
# the C++ library is part of ours: the one of this NDK would not load on devices with memory pages of 16 KB
target_link_options(ibl PRIVATE -Wl,-z,max-page-size=16384 -Wl,--no-undefined -Wl,--exclude-libs,ALL)
target_link_libraries(ibl android log EGL GLESv2 OpenSLES dl m z)
