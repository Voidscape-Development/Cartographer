cmake_minimum_required(VERSION 3.28...3.30)

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/common/bootstrap.cmake" NO_POLICY_SCOPE)

set(_mln "${CMAKE_CURRENT_SOURCE_DIR}/deps/maplibre-native")
if(CMAKE_HOST_WIN32)
  # MapLibre Native resolves its Windows dependencies (curl, libuv, image codecs) through its vendored vcpkg
  set(VCPKG_OVERLAY_TRIPLETS "${_mln}/platform/windows/vendor/vcpkg-custom-triplets")
  set(VCPKG_TARGET_TRIPLET x64-windows)
  set(CMAKE_TOOLCHAIN_FILE "${_mln}/platform/windows/vendor/vcpkg/scripts/buildsystems/vcpkg.cmake")
endif()

project(${_name} VERSION ${_version})

# MapLibre Native is added before the OBS compiler configuration so it builds with its own warning flags
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(BUILD_TESTING OFF)
set(MLN_WITH_GLFW OFF)
set(MLN_WITH_WERROR OFF)
set(MLN_WITH_RTTI ON)
set(MLN_USE_BUILTIN_ICU ON)
if(APPLE)
  set(MLN_WITH_METAL ON)
else()
  set(MLN_WITH_OPENGL ON)
  if(NOT WIN32)
    set(MLN_WITH_EGL ON)
  endif()
endif()
set(CMAKE_COMPILE_WARNING_AS_ERROR OFF) # The CI presets enable it globally; it should only apply to the plugin
add_subdirectory("${_mln}" EXCLUDE_FROM_ALL)
unset(CMAKE_COMPILE_WARNING_AS_ERROR)

# The OBS Xcode attributes are project-wide, so the error setting has to be lifted per MapLibre target
function(_allow_warnings directory)
  get_property(targets DIRECTORY "${directory}" PROPERTY BUILDSYSTEM_TARGETS)
  if(targets)
    set_target_properties(${targets} PROPERTIES XCODE_ATTRIBUTE_GCC_TREAT_WARNINGS_AS_ERRORS NO)
  endif()
  get_property(subdirectories DIRECTORY "${directory}" PROPERTY SUBDIRECTORIES)
  foreach(subdirectory IN LISTS subdirectories)
    _allow_warnings("${subdirectory}")
  endforeach()
endfunction()
_allow_warnings("${_mln}")

include(compilerconfig)
include(defaults)
include(helpers)
if(WIN32)
  # The vcpkg toolchain's CMAKE_PREFIX_PATH variable hides the cached one holding the OBS dependencies
  list(APPEND CMAKE_PREFIX_PATH $CACHE{CMAKE_PREFIX_PATH})
endif()

add_library(${CMAKE_PROJECT_NAME} MODULE)

find_package(libobs REQUIRED)
find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Network)
if(APPLE AND TARGET WrapOpenGL::WrapOpenGL)
  # Qt's OpenGL wrapper still links the AGL framework, which the macOS 26 SDK no longer ships
  get_target_property(_gl_libraries WrapOpenGL::WrapOpenGL INTERFACE_LINK_LIBRARIES)
  list(FILTER _gl_libraries EXCLUDE REGEX "AGL")
  set_target_properties(WrapOpenGL::WrapOpenGL PROPERTIES INTERFACE_LINK_LIBRARIES "${_gl_libraries}")
endif()
target_link_libraries(
  ${CMAKE_PROJECT_NAME}
  PRIVATE OBS::libobs Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network Mapbox::Map
)
target_compile_options(
  ${CMAKE_PROJECT_NAME}
  PRIVATE $<$<C_COMPILER_ID:Clang,AppleClang>:-Wno-quoted-include-in-framework-header -Wno-comma>
)
if(CMAKE_SYSTEM_NAME STREQUAL Linux)
  # Keep the statically linked MapLibre symbols private to the plugin
  target_link_options(${CMAKE_PROJECT_NAME} PRIVATE -Wl,--exclude-libs,ALL)
endif()
set_target_properties(${CMAKE_PROJECT_NAME} PROPERTIES CXX_STANDARD 20)

target_sources(
  ${CMAKE_PROJECT_NAME}
  PRIVATE src/plugin-main.cpp src/map-style.cpp src/map-renderer.cpp src/map-source.cpp src/map-editor.cpp
)

set_target_properties_plugin(${CMAKE_PROJECT_NAME} PROPERTIES OUTPUT_NAME ${_name})
