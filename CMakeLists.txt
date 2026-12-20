cmake_minimum_required(VERSION 3.28)

############################################################
# set global paths
############################################################
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include_directories(include)

############################################################
# init project
############################################################
project(libbw64 VERSION 0.10.0)
# The build standard rewrites every target of the top-level source folder, so it applies only to a root build of this
# library, never to a consumer that adds libbw64 as a subproject. It needs CMake 3.19 (cmake_language(DEFER)).
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR AND NOT CMAKE_VERSION VERSION_LESS 3.19)
  include(cmake/BuildStandard.cmake)
endif()

if(${PROJECT_SOURCE_DIR} STREQUAL ${CMAKE_SOURCE_DIR})
  set(IS_ROOT_PROJECT TRUE)
else()
  set(IS_ROOT_PROJECT FALSE)
endif()

string(TIMESTAMP PROJECT_BUILD_DATE)
set(PROJECT_DESCRIPTION "ITU-R BS.2088 Library")

############################################################
# add new CMAKE_BUILD_TYPE coverage
############################################################
SET(CMAKE_CXX_FLAGS_COVERAGE "${CMAKE_CXX_FLAGS_DEBUG} --coverage")
SET(CMAKE_EXE_LINKER_FLAGS_COVERAGE "${CMAKE_EXE_LINKER_FLAGS_DEBUG} --coverage")
SET(CMAKE_SHARED_LINKER_FLAGS_COVERAGE "${CMAKE_SHARED_LINKER_FLAGS_DEBUG} --coverage")

############################################################
# user config options
############################################################
include(FeatureSummary)
option(BW64_EXAMPLES "Build examples" ${IS_ROOT_PROJECT})
option(BW64_UNIT_TESTS "Build units tests" ${IS_ROOT_PROJECT})
option(BW64_PACKAGE_AND_INSTALL "Package and install libbw64" ${IS_ROOT_PROJECT})
# The optional compiled audio file layer (include/bw64/audio_file.hpp). On in a root build, so it is built, tested and
# analysed with the rest; off when libbw64 is a subproject, where the library stays header-only.
if(IS_ROOT_PROJECT AND NOT WIN32)
  set(BW64_AUDIO_FILE_DEFAULT ON)
else()
  # Windows: the layer's tests use POSIX calls (statvfs) and need C++17, which a Windows root build does not set.
  set(BW64_AUDIO_FILE_DEFAULT OFF)
endif()
option(BW64_AUDIO_FILE "Build the compiled audio file layer (bw64_audio)" ${BW64_AUDIO_FILE_DEFAULT})
# Which code reads and writes the files in that layer: AUTO is AudioToolbox on Apple when the framework is found, the code
# of libbw64 otherwise. AUDIOTOOLBOX and LIBBW64 are errors at configure time when they cannot be had.
set(BW64_AUDIO_BACKEND AUTO CACHE STRING "Backend of the audio file layer: AUTO, AUDIOTOOLBOX or LIBBW64")
set_property(CACHE BW64_AUDIO_BACKEND PROPERTY STRINGS AUTO AUDIOTOOLBOX LIBBW64)
set(INSTALL_LIB_DIR lib CACHE PATH "Installation directory for libraries")
set(INSTALL_BIN_DIR bin CACHE PATH "Installation directory for executables")
set(INSTALL_INCLUDE_DIR include CACHE PATH "Installation directory for header files")
if(WIN32 AND NOT CYGWIN)
  set(INSTALL_CMAKE_DIR CMake CACHE PATH "Installation directory for CMake files")
else()
  set(INSTALL_CMAKE_DIR share/cmake/bw64 CACHE PATH "Installation directory for CMake files")
endif()

############################################################
# configure files
############################################################
configure_file(
  "${CMAKE_CURRENT_SOURCE_DIR}/config/version.hpp.in"
  "${CMAKE_CURRENT_BINARY_DIR}/version.hpp")

############################################################
# choose the backend of the audio file layer
############################################################
set(BW64_AUDIO_BACKEND_CHOSEN "")
if(BW64_AUDIO_FILE)
  if(NOT BW64_AUDIO_BACKEND MATCHES "^(AUTO|AUDIOTOOLBOX|LIBBW64)$")
    message(FATAL_ERROR "BW64_AUDIO_BACKEND is '${BW64_AUDIO_BACKEND}': it must be AUTO, AUDIOTOOLBOX or LIBBW64")
  endif()
  set(_bw64_have_audiotoolbox FALSE)
  if(APPLE)
    find_library(BW64_AUDIOTOOLBOX_FRAMEWORK AudioToolbox)
    find_library(BW64_COREFOUNDATION_FRAMEWORK CoreFoundation)
    if(BW64_AUDIOTOOLBOX_FRAMEWORK AND BW64_COREFOUNDATION_FRAMEWORK)
      set(_bw64_have_audiotoolbox TRUE)
    endif()
  endif()
  if(BW64_AUDIO_BACKEND STREQUAL "AUTO")
    if(_bw64_have_audiotoolbox)
      set(BW64_AUDIO_BACKEND_CHOSEN AUDIOTOOLBOX)
    else()
      set(BW64_AUDIO_BACKEND_CHOSEN LIBBW64)
    endif()
  elseif(BW64_AUDIO_BACKEND STREQUAL "AUDIOTOOLBOX")
    if(NOT _bw64_have_audiotoolbox)
      message(FATAL_ERROR "BW64_AUDIO_BACKEND=AUDIOTOOLBOX: the AudioToolbox and CoreFoundation frameworks are not available (not an Apple platform, or not found)")
    endif()
    set(BW64_AUDIO_BACKEND_CHOSEN AUDIOTOOLBOX)
  else()
    set(BW64_AUDIO_BACKEND_CHOSEN LIBBW64)
  endif()
  message(STATUS "libbw64 audio file layer: backend ${BW64_AUDIO_BACKEND_CHOSEN} (BW64_AUDIO_BACKEND=${BW64_AUDIO_BACKEND})")
endif()

############################################################
# add targets
############################################################
add_subdirectory(src)

if(BW64_EXAMPLES)
  add_subdirectory(examples)
endif()

if(BW64_UNIT_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

############################################################
# FeatureSummary
############################################################
add_feature_info(BW64_EXAMPLES ${BW64_EXAMPLES} "Build examples")
add_feature_info(BW64_UNIT_TESTS ${BW64_UNIT_TESTS} "Build units tests")
add_feature_info(BW64_PACKAGE_AND_INSTALL ${BW64_PACKAGE_AND_INSTALL} "Package and install libbw64")
add_feature_info(BW64_AUDIO_FILE ${BW64_AUDIO_FILE} "Build the compiled audio file layer (backend ${BW64_AUDIO_BACKEND_CHOSEN})")
feature_summary(WHAT ALL)

#########################################################
# very minimal cpack configuration
#########################################################
if(BW64_PACKAGE_AND_INSTALL)
  include(InstallRequiredSystemLibraries)
  set (CPACK_PACKAGE_VERSION_MAJOR "${PROJECT_VERSION_MAJOR}")
  set (CPACK_PACKAGE_VERSION_MINOR "${PROJECT_VERSION_MINOR}")
  set (CPACK_PACKAGE_VERSION_PATCH "${PROJECT_VERSION_PATCH}")
  set (CPACK_GENERATOR "TGZ;ZIP")
  include (CPack)

  #########################################################
  # custom uninstall target
  #########################################################
  configure_file(
      "${CMAKE_CURRENT_SOURCE_DIR}/cmake/uninstall.cmake.in"
      "${CMAKE_CURRENT_BINARY_DIR}/uninstall.cmake"
      IMMEDIATE @ONLY
  )
  add_custom_target(uninstall COMMAND ${CMAKE_COMMAND} -P ${CMAKE_CURRENT_BINARY_DIR}/uninstall.cmake)
endif()
