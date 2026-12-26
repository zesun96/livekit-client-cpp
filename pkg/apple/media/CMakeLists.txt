set(miniaudio "${LKC_APPLE_PREFIX}/miniaudio")
if(IOS)
  # miniaudio configures AVAudioSession using the Objective-C API.
  set_source_files_properties("${miniaudio}/miniaudio.c" PROPERTIES LANGUAGE OBJC)
endif()
add_library(media_capture_audio STATIC
  "${miniaudio}/miniaudio.c"
  "${MEDIA_CAPTURE_ROOT}/src/audio/miniaudio_audio_capture.cpp"
  "${MEDIA_CAPTURE_ROOT}/src/audio/miniaudio_audio_playback.cpp")
target_include_directories(media_capture_audio PRIVATE "${miniaudio}")
add_library(media_capture_video STATIC video.mm)
target_compile_options(media_capture_video PRIVATE -fobjc-arc)
foreach(component IN ITEMS audio video)
  target_include_directories(media_capture_${component} PUBLIC
    "$<BUILD_INTERFACE:${MEDIA_CAPTURE_ROOT}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
  set_target_properties(media_capture_${component} PROPERTIES POSITION_INDEPENDENT_CODE ON)
endforeach()
add_library(media_capture::audio ALIAS media_capture_audio)
add_library(media_capture::camera ALIAS media_capture_video)
add_library(media_capture::screen ALIAS media_capture_video)
install(TARGETS media_capture_audio media_capture_video EXPORT LiveKitClientTargets
  ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}")
install(DIRECTORY "${MEDIA_CAPTURE_ROOT}/include/media_capture" DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
