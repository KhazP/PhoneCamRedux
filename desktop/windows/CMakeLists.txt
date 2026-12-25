cmake_minimum_required(VERSION 3.24)

project(PhoneCamWindowsReceiver LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Link the MSVC C/C++ runtime statically (/MT) so the shipped exe and the
# Session-0 virtual-camera DLL carry no dependency on the VC++ redistributable.
# (The prebuilt FFmpeg DLLs still use the dynamic runtime; the package ships the
# VC runtime DLLs app-local to cover those.)
if(MSVC)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

if(NOT TARGET phonecam-core)
  include(CTest)
  find_package(Threads REQUIRED)
  add_library(phonecam-core STATIC
    ../core/rtp_hevc.cpp ../core/control_parser.cpp ../core/playout_buffer.cpp
    ../core/phonecam_client.cpp ../core/discovery.cpp ../core/receiver_connection.cpp
    ../core/phonecam_beacon.cpp ../core/transport_policy.cpp)
  target_include_directories(phonecam-core PUBLIC ../core)
  target_link_libraries(phonecam-core PUBLIC Threads::Threads)
  if(WIN32)
    target_compile_definitions(phonecam-core PUBLIC NOMINMAX)
    target_link_libraries(phonecam-core PUBLIC ws2_32 iphlpapi dnsapi)
  endif()
  if(BUILD_TESTING)
  add_executable(pipeline-tests ../tests/pipeline_tests.cpp)
  target_link_libraries(pipeline-tests PRIVATE phonecam-core)
  add_test(NAME pipeline-memory-tests COMMAND pipeline-tests)
  add_test(NAME pipeline-network-tests COMMAND pipeline-tests --network)
  set_tests_properties(pipeline-network-tests PROPERTIES TIMEOUT 30)
    add_executable(conformance-tests ../tests/conformance_tests.cpp)
    target_link_libraries(conformance-tests PRIVATE phonecam-core)
    if(MSVC)
      target_compile_options(conformance-tests PRIVATE /UNDEBUG)
    else()
      target_compile_options(conformance-tests PRIVATE -UNDEBUG)
    endif()
    add_test(NAME conformance-tests COMMAND conformance-tests "${CMAKE_CURRENT_SOURCE_DIR}/../../docs/protocol-vectors")
  endif()
endif()

if(BUILD_TESTING)
  add_executable(bgr-to-bgra-tests tests/test_bgr_to_bgra.cpp)
  target_include_directories(bgr-to-bgra-tests PRIVATE src)
  add_test(NAME bgr-to-bgra-tests COMMAND bgr-to-bgra-tests)
endif()

set(FFMPEG_ROOT "" CACHE PATH "Path to an LGPL FFmpeg build containing include/ and lib/")
if(NOT FFMPEG_ROOT)
  if(DEFINED ENV{FFMPEG_ROOT} AND EXISTS "$ENV{FFMPEG_ROOT}")
    set(FFMPEG_ROOT "$ENV{FFMPEG_ROOT}")
  elseif(EXISTS "C:/vcpkg/installed/x64-windows")
    set(FFMPEG_ROOT "C:/vcpkg/installed/x64-windows")
  endif()
endif()

find_path(FFMPEG_INCLUDE_DIR libavformat/avformat.h
  PATHS
    "${FFMPEG_ROOT}/include"
    "$ENV{FFMPEG_ROOT}/include"
)
find_library(FFMPEG_AVFORMAT avformat PATHS "${FFMPEG_ROOT}/lib" "$ENV{FFMPEG_ROOT}/lib")
find_library(FFMPEG_AVCODEC avcodec PATHS "${FFMPEG_ROOT}/lib" "$ENV{FFMPEG_ROOT}/lib")
find_library(FFMPEG_AVUTIL avutil PATHS "${FFMPEG_ROOT}/lib" "$ENV{FFMPEG_ROOT}/lib")
find_library(FFMPEG_SWSCALE swscale PATHS "${FFMPEG_ROOT}/lib" "$ENV{FFMPEG_ROOT}/lib")

if(NOT FFMPEG_INCLUDE_DIR OR NOT FFMPEG_AVFORMAT OR NOT FFMPEG_AVCODEC OR NOT FFMPEG_AVUTIL OR NOT FFMPEG_SWSCALE)
  message(WARNING "FFmpeg not found. Skipping phonecam-receiver build.")
else()
  if(WIN32)
  # Media Foundation Custom Media Source COM DLL
  add_library(phonecam-mf-source SHARED
    src/mf_source_dll.cpp
    src/virtual_camera_ipc.h
  )
  target_link_libraries(phonecam-mf-source PRIVATE mfplat mfuuid shlwapi ole32 oleaut32 user32 advapi32)

  # PhoneCam Receiver Executable
  add_executable(phonecam-receiver
    src/main.cpp
    src/mf_virtual_camera.cpp
    src/mf_virtual_camera.h
    src/virtual_camera_ipc.h
  )

  else()
    add_executable(phonecam-receiver src/portable_receiver.cpp)
    target_compile_definitions(phonecam-receiver PRIVATE PHONECAM_WITH_SOFTCAM=0)
  endif()

  target_include_directories(phonecam-receiver PRIVATE "${FFMPEG_INCLUDE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/../core")
  target_link_libraries(phonecam-receiver PRIVATE
    phonecam-core
    "${FFMPEG_AVFORMAT}"
    "${FFMPEG_AVCODEC}"
    "${FFMPEG_AVUTIL}"
    "${FFMPEG_SWSCALE}"
  )

  if(WIN32)
    target_link_libraries(phonecam-receiver PRIVATE user32 gdi32 ws2_32 shell32 d3d11 dxgi mfplat mf mfuuid mfreadwrite ole32 oleaut32 shlwapi advapi32)
    add_dependencies(phonecam-receiver phonecam-mf-source)
    add_custom_command(TARGET phonecam-receiver POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/scripts/Install-PhoneCamFirewallRules.ps1" "$<TARGET_FILE_DIR:phonecam-receiver>")

    # PhoneCam Camera Verifier (Standalone Out-of-Process Executable)
    add_executable(phonecam-camera-verifier
      src/verifier_main.cpp
      src/mf_virtual_camera.cpp
      src/mf_virtual_camera.h
      src/virtual_camera_ipc.h
    )
    target_link_libraries(phonecam-camera-verifier PRIVATE user32 gdi32 ws2_32 shell32 d3d11 dxgi mfplat mf mfuuid mfreadwrite ole32 oleaut32 shlwapi advapi32)

    # Frame Server Source Compliance Test
    add_executable(test-source-compliance
      tests/test_source_compliance.cpp
    )
    target_link_libraries(test-source-compliance PRIVATE user32 mfplat mf mfuuid ole32 oleaut32 shlwapi)
    add_dependencies(test-source-compliance phonecam-mf-source)

    # DirectShow Consumer Verification Test
    add_executable(test-directshow-consumer
      tests/test_directshow_consumer.cpp
    )
    target_link_libraries(test-directshow-consumer PRIVATE user32 strmiids ole32 oleaut32 shlwapi)
    add_dependencies(test-directshow-consumer phonecam-mf-source)

    # Standalone IPC test-pattern source (phone-free real-frame pipeline test)
    add_executable(phonecam-ipc-testsource
      tests/ipc_test_source.cpp
      src/virtual_camera_ipc.h
    )
    target_link_libraries(phonecam-ipc-testsource PRIVATE advapi32)

    # Capture-engine consumer test: reproduces the real-app capture path (DevProxy)
    # that fails where SourceReader (verifier) succeeds.
    add_executable(test-capture-engine
      tests/test_capture_engine.cpp
    )
    target_link_libraries(test-capture-engine PRIVATE mfplat mf mfuuid ole32 oleaut32)

    # Copy FFmpeg runtime DLLs to build directory post-build if directory exists
    if(EXISTS "${FFMPEG_ROOT}/bin")
      add_custom_command(TARGET phonecam-receiver POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
          "${FFMPEG_ROOT}/bin"
          "$<TARGET_FILE_DIR:phonecam-receiver>"
        COMMENT "Copying FFmpeg runtime DLLs to target binary directory"
      )
    endif()
  endif()
endif()

if(BUILD_TESTING AND TARGET phonecam-receiver)
  add_test(NAME receiver-self-test COMMAND phonecam-receiver --self-test --frames 3 --fps 240 --no-preview --no-softcam)
  add_test(NAME receiver-invalid-fps COMMAND phonecam-receiver --self-test --fps nan --no-preview --no-softcam)
  set_tests_properties(receiver-invalid-fps PROPERTIES WILL_FAIL TRUE)
endif()

if(BUILD_TESTING)
  add_executable(frame-fit-tests tests/test_frame_fit.cpp)
  target_include_directories(frame-fit-tests PRIVATE src)
  add_test(NAME frame-fit-tests COMMAND frame-fit-tests)
endif()
