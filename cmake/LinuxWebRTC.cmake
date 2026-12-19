# The Linux WebRTC package bundles BoringSSL. Only the SDK's E2EE sources should
# see its headers. libwebsockets needs the system OpenSSL headers instead.
function(lkc_configure_linux_webrtc target)
  set(crypto_sources
    src/core/e2ee/frame_crypto_transformer.cpp
    src/core/e2ee/key_provider.cpp)
  set_property(SOURCE ${crypto_sources} APPEND PROPERTY INCLUDE_DIRECTORIES
    "${libwebrtc_SOURCE_DIR}/include/third_party/boringssl/src/include")

  # LiveKit's archive prefixes BoringSSL exports with LK_ but omits the generated
  # prefix header. Derive it from the selected archive, allowing unprefixed builds.
  set(archive "${libwebrtc_SOURCE_DIR}/lib/libwebrtc.a")
  execute_process(
    COMMAND "${CMAKE_NM}" -gj --defined-only "${archive}"
    COMMAND grep -E "^LK_[a-zA-Z_][a-zA-Z0-9_]*$"
    RESULTS_VARIABLE results OUTPUT_VARIABLE symbols ERROR_QUIET)
  # grep exits with 1 when the archive has no prefixed symbols.
  if(NOT results MATCHES "^0;[01]$")
    message(FATAL_ERROR "Cannot inspect ${archive} with ${CMAKE_NM} and grep: ${results}")
  endif()
  if(symbols MATCHES "LK_EVP_sha256")
    string(REPLACE "\n" ";" symbols "${symbols}")
    list(REMOVE_DUPLICATES symbols)
    set(header "#pragma once\n")
    foreach(symbol IN LISTS symbols)
      if(symbol MATCHES "^LK_(.+)$")
        string(APPEND header "#define ${CMAKE_MATCH_1} ${symbol}\n")
      endif()
    endforeach()
    file(GENERATE OUTPUT "${PROTO_BINARY_DIR}/boringssl_prefix_symbols.h" CONTENT "${header}")
    set_property(SOURCE ${crypto_sources} APPEND PROPERTY COMPILE_DEFINITIONS BORINGSSL_PREFIX=LK)
  endif()

  # The M144 package uses these flags for its public headers and C++ ABI.
  target_compile_definitions(${target} PUBLIC
    $<BUILD_INTERFACE:WEBRTC_POSIX>
    $<BUILD_INTERFACE:WEBRTC_LINUX>
    $<BUILD_INTERFACE:WEBRTC_USE_X11>
    $<BUILD_INTERFACE:WEBRTC_ENABLE_PROTOBUF=0>
    $<BUILD_INTERFACE:WEBRTC_STRICT_FIELD_TRIALS=0>
    $<BUILD_INTERFACE:WEBRTC_HAVE_SCTP>
    $<BUILD_INTERFACE:WEBRTC_INCLUDE_INTERNAL_AUDIO_DEVICE>
    $<BUILD_INTERFACE:WEBRTC_ENCODER_PSNR_STATS>
    $<BUILD_INTERFACE:RTC_USE_LIBAOM_AV1_ENCODER>
    $<BUILD_INTERFACE:RTC_ENABLE_VP9>
    $<BUILD_INTERFACE:RTC_ENABLE_H265>
    $<BUILD_INTERFACE:RTC_DAV1D_IN_INTERNAL_DECODER_FACTORY>
    $<BUILD_INTERFACE:ABSL_ALLOCATOR_NOTHROW=1>)
  target_link_libraries(${target} PRIVATE ${CMAKE_DL_LIBS} pthread rt m)
  if(BUILD_SHARED_LIBS)
    # Keep WebRTC's bundled BoringSSL private from libwebsockets' OpenSSL.
    target_link_options(${target} PRIVATE "LINKER:--exclude-libs,libwebrtc.a" "LINKER:-z,defs")
  endif()
endfunction()
