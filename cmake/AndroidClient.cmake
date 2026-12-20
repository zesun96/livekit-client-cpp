# Dependencies here target the device. protoc must run on the build host.
set(LKC_ANDROID_PREFIX "" CACHE PATH "Android dependency prefix for the selected ABI")
option(LKC_ANDROID_BUILD_JNI "Build the Java bridge" ON)
option(LKC_ANDROID_BUILD_SMOKE "Build Android offline consumers" OFF)
if(NOT BUILD_SHARED_LIBS OR NOT USE_SYSTEM_PROTOBUF)
  message(FATAL_ERROR "Android packages require BUILD_SHARED_LIBS=ON and USE_SYSTEM_PROTOBUF=ON")
endif()
if(NOT EXISTS "${LKC_ANDROID_PREFIX}/lib/libprotobuf.a")
  message(FATAL_ERROR "Set LKC_ANDROID_PREFIX to the prepared Android ABI prefix")
endif()
set(LKC_LIBUV_TARGET "")
set(LKC_LIBWEBSOCKETS_TARGET)
foreach(name IN ITEMS lkwebsockets mbedtls mbedx509 mbedcrypto everest p256m)
  list(APPEND LKC_LIBWEBSOCKETS_TARGET "${LKC_ANDROID_PREFIX}/lib/lib${name}.a")
endforeach()

function(lkc_configure_android target)
  # The NDK's legacy macro collides with livekit::ClientInfo::ANDROID.
  target_compile_options(livekit_proto PRIVATE -UANDROID)
  target_compile_options(${target} PRIVATE -UANDROID)
  set_property(SOURCE src/core/e2ee/frame_crypto_transformer.cpp src/core/e2ee/key_provider.cpp
    APPEND PROPERTY INCLUDE_DIRECTORIES
    "${libwebrtc_SOURCE_DIR}/include/third_party/boringssl/src/include")
  target_compile_definitions(${target} PRIVATE
    WEBRTC_POSIX WEBRTC_LINUX WEBRTC_ANDROID WEBRTC_ENABLE_PROTOBUF=0
    WEBRTC_STRICT_FIELD_TRIALS=0 WEBRTC_HAVE_SCTP WEBRTC_INCLUDE_INTERNAL_AUDIO_DEVICE
    WEBRTC_ENCODER_PSNR_STATS RTC_USE_LIBAOM_AV1_ENCODER RTC_ENABLE_H265
    RTC_DAV1D_IN_INTERNAL_DECODER_FACTORY ABSL_ALLOCATOR_NOTHROW=1)
  target_link_libraries(${target} PRIVATE android log dl m camera2ndk mediandk OpenSLES)
  target_link_options(${target} PRIVATE "LINKER:--exclude-libs,ALL"
    "LINKER:-z,defs" "LINKER:-z,max-page-size=16384")
  # Android's APK loader looks for the unversioned library.
  set_property(TARGET ${target} PROPERTY VERSION)
  set_property(TARGET ${target} PROPERTY SOVERSION)
  if(LKC_ANDROID_BUILD_JNI)
    add_library(livekitclient_java SHARED pkg/java/src/main/cpp/livekit_jni.cpp)
    target_link_libraries(livekitclient_java PRIVATE ${target})
    target_link_options(livekitclient_java PRIVATE "LINKER:-z,defs" "LINKER:-z,max-page-size=16384")
    install(TARGETS livekitclient_java LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
  endif()
  if(LKC_ANDROID_BUILD_SMOKE)
    add_executable(android_c_smoke test/consumer/main.c)
    target_link_libraries(android_c_smoke PRIVATE ${target})
    add_executable(android_cpp_smoke test/consumer/main.cpp)
    target_link_libraries(android_cpp_smoke PRIVATE ${target})
    add_library(framecheck SHARED pkg/android/tests/framecheck.cpp)
    target_link_libraries(framecheck PRIVATE ${target})
  endif()
endfunction()
