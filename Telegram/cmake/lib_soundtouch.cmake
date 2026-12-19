# This file is part of FAgram Desktop,
# the unofficial desktop client based on Telegram Desktop.
#
# For license and copyright information please follow this link:
# https://github.com/fagramdesktop/fadesktop/blob/dev/LEGAL

add_library(lib_soundtouch STATIC)
init_target(lib_soundtouch "(external)")

add_library(tdesktop::lib_soundtouch ALIAS lib_soundtouch)

set(soundtouch_loc ${third_party_loc}/soundtouch)

if (MSVC)
    add_library(lib_soundtouch_warnings_off INTERFACE)
    target_compile_options(lib_soundtouch_warnings_off
    INTERFACE
        /W0
        /WX-)
endif()

nice_target_sources(lib_soundtouch ${soundtouch_loc}
PRIVATE
    include/FIFOSampleBuffer.h
    include/FIFOSamplePipe.h
    include/SoundTouch.h
    include/soundtouch_config.h
    include/STTypes.h
    source/SoundTouch/AAFilter.cpp
    source/SoundTouch/AAFilter.h
    source/SoundTouch/cpu_detect.h
    source/SoundTouch/cpu_detect_x86.cpp
    source/SoundTouch/FIFOSampleBuffer.cpp
    source/SoundTouch/FIRFilter.cpp
    source/SoundTouch/FIRFilter.h
    source/SoundTouch/InterpolateCubic.cpp
    source/SoundTouch/InterpolateCubic.h
    source/SoundTouch/InterpolateLinear.cpp
    source/SoundTouch/InterpolateLinear.h
    source/SoundTouch/InterpolateShannon.cpp
    source/SoundTouch/InterpolateShannon.h
    source/SoundTouch/RateTransposer.cpp
    source/SoundTouch/RateTransposer.h
    source/SoundTouch/SoundTouch.cpp
    source/SoundTouch/sse_optimized.cpp
    source/SoundTouch/TDStretch.cpp
    source/SoundTouch/TDStretch.h
)

target_compile_definitions(lib_soundtouch
PUBLIC
    SOUNDTOUCH_FLOAT_SAMPLES=1
    ST_NO_EXCEPTION_HANDLING=1
)

target_include_directories(lib_soundtouch
PUBLIC
    ${soundtouch_loc}/include
PRIVATE
    ${soundtouch_loc}/source/SoundTouch
)

if (MSVC)
    target_link_libraries(lib_soundtouch PRIVATE lib_soundtouch_warnings_off)
else()
    target_compile_options(lib_soundtouch PRIVATE -w)
endif()
