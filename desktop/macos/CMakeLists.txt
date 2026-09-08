cmake_minimum_required(VERSION 3.24)
project(PhoneCamMacos LANGUAGES CXX OBJCXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# macOS receiver Cocoa app
add_executable(phonecam-receiver
  src/main.mm
  src/phonecam_ipc.h
)

target_include_directories(phonecam-receiver PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(phonecam-receiver PRIVATE
  phonecam-core
  "-framework Cocoa"
  "-framework VideoToolbox"
  "-framework CoreMedia"
  "-framework CoreVideo"
  "-framework AVFoundation"
  "-framework QuartzCore"
  "-framework CoreImage"
)

set_target_properties(phonecam-receiver PROPERTIES
  MACOSX_BUNDLE TRUE
  MACOSX_BUNDLE_BUNDLE_NAME "PhoneCam Receiver"
  MACOSX_BUNDLE_GUI_IDENTIFIER "com.phonecam.receiver"
  MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/Info-Receiver.plist"
  XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "com.phonecam.receiver"
  XCODE_ATTRIBUTE_CODE_SIGN_IDENTITY ""
  XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED "NO"
)
target_compile_options(phonecam-receiver PRIVATE -fobjc-arc)

# CoreMediaIO Camera Extension target
add_executable(PhoneCamCMIO EXCLUDE_FROM_ALL
  src/cmio_extension.mm
  src/phonecam_ipc.h
)

add_executable(phonecam-camera-extension ALIAS PhoneCamCMIO)

target_include_directories(PhoneCamCMIO PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(PhoneCamCMIO PRIVATE
  phonecam-core
  "-framework Foundation"
  "-framework CoreMedia"
  "-framework CoreMediaIO"
  "-framework CoreVideo"
)

set_target_properties(PhoneCamCMIO PROPERTIES
  MACOSX_BUNDLE TRUE
  BUNDLE_EXTENSION "systemextension"
  MACOSX_BUNDLE_BUNDLE_NAME "PhoneCamCMIO"
  MACOSX_BUNDLE_GUI_IDENTIFIER "com.phonecam.PhoneCamCMIO"
  MACOSX_BUNDLE_BUNDLE_VERSION "1.0.0"
  MACOSX_BUNDLE_SHORT_VERSION_STRING "1.0.0"
  MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/Info-Extension.plist"
  XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "com.phonecam.PhoneCamCMIO"
  XCODE_ATTRIBUTE_CODE_SIGN_IDENTITY ""
  XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED "NO"
)
