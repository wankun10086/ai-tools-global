cmake_minimum_required(VERSION 3.24)
project(DemoFrame VERSION 0.1.0 LANGUAGES CXX)
if(NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "Use the x64 MSVC toolchain with a Windows 11 SDK")
endif()
add_executable(DemoFrame WIN32
  src/Main.cpp src/Canvas.cpp src/Studio.cpp src/Session.cpp
  src/capture/Capture.cpp src/media/Media.cpp src/render/Renderer.cpp
  tests/Verify.cpp tests/StudioCheck.cpp tests/Soak.cpp)
target_compile_features(DemoFrame PRIVATE cxx_std_20)
target_include_directories(DemoFrame PRIVATE src)
target_compile_definitions(DemoFrame PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE WINVER=0x0A00 _WIN32_WINNT=0x0A00)
target_compile_options(DemoFrame PRIVATE /W4 /permissive- /utf-8 /EHsc /Zc:__cplusplus /bigobj)
set_property(TARGET DemoFrame PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
target_link_libraries(DemoFrame PRIVATE windowsapp d3d11 d3dcompiler dxgi d2d1 dwrite dwmapi
  mfplat mf mfreadwrite mfuuid ole32 user32 gdi32 gdiplus shcore shell32 comdlg32 winmm advapi32 uuid)
target_link_options(DemoFrame PRIVATE /DYNAMICBASE /NXCOMPAT /HIGHENTROPYVA)
enable_testing()
add_test(NAME video-pipeline COMMAND DemoFrame --verify verification)
add_test(NAME window-privacy COMMAND DemoFrame --verify-window verification)
add_test(NAME recorder-lifecycle COMMAND DemoFrame --verify-studio verification)
set_tests_properties(video-pipeline window-privacy recorder-lifecycle PROPERTIES TIMEOUT 170 RUN_SERIAL TRUE)
