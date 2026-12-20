# Use Android's Camera2 and ImageReader instead of desktop capture backends.
set(MEDIA_CAPTURE_MINIAUDIO_ROOT "" CACHE PATH "Directory containing miniaudio.c")
if(NOT EXISTS "${MEDIA_CAPTURE_MINIAUDIO_ROOT}/miniaudio.c")
  message(FATAL_ERROR "Set MEDIA_CAPTURE_MINIAUDIO_ROOT to the miniaudio source directory")
endif()
add_library(media_capture_audio STATIC
  "${MEDIA_CAPTURE_MINIAUDIO_ROOT}/miniaudio.c"
  "${MEDIA_CAPTURE_ROOT}/src/audio/miniaudio_audio_capture.cpp"
  "${MEDIA_CAPTURE_ROOT}/src/audio/miniaudio_audio_playback.cpp")
target_include_directories(media_capture_audio PRIVATE "${MEDIA_CAPTURE_MINIAUDIO_ROOT}")
add_library(media_capture_camera OBJECT camera_android.cpp)
add_library(media_capture_screen OBJECT screen_android.cpp)
foreach(component IN ITEMS audio camera screen)
  add_library(media_capture::${component} ALIAS media_capture_${component})
  target_include_directories(media_capture_${component}
    PUBLIC "${MEDIA_CAPTURE_ROOT}/include"
    PRIVATE "${libwebrtc_SOURCE_DIR}/include/third_party/libyuv/include")
  set_target_properties(media_capture_${component} PROPERTIES POSITION_INDEPENDENT_CODE ON)
endforeach()
install(DIRECTORY "${MEDIA_CAPTURE_ROOT}/include/media_capture" DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
