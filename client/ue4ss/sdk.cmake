set(UE4SS_ROOT "${CMAKE_SOURCE_DIR}/references/UE4SS/current")
if(NOT EXISTS "${UE4SS_ROOT}/deps/first/Unreal/include/Unreal/UObject.hpp")
    message(FATAL_ERROR "Fetch the pinned UE4SS SDK and Unreal submodule first. See README.md.")
endif()
find_package(Python3 REQUIRED COMPONENTS Interpreter)
get_filename_component(MSVC_TOOLS "${CMAKE_LINKER}" DIRECTORY)
execute_process(COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/prepare_ue4ss.py"
    "${MSVC_TOOLS}" "${CMAKE_BINARY_DIR}/ue4ss-sdk" COMMAND_ERROR_IS_FATAL ANY)
add_library(UE4SS_SDK SHARED IMPORTED)
set_target_properties(UE4SS_SDK PROPERTIES
    IMPORTED_IMPLIB "${CMAKE_BINARY_DIR}/ue4ss-sdk/UE4SS.lib"
    IMPORTED_LOCATION "${CMAKE_SOURCE_DIR}/references/UE4SS/sdk-83330635/ue4ss/UE4SS.dll")
file(GLOB UE4SS_FIRST_INCLUDES "${UE4SS_ROOT}/deps/first/*/include")
target_include_directories(UE4SS_SDK SYSTEM INTERFACE
    "${UE4SS_ROOT}/UE4SS/include" "${UE4SS_ROOT}/UE4SS/generated_include"
    ${UE4SS_FIRST_INCLUDES}
    "${UE4SS_ROOT}/deps/first/Unreal/generated_include"
    "${UE4SS_ROOT}/deps/first/Unreal/include/Unreal"
    "${UE4SS_ROOT}/deps/first/Unreal/include/Unreal/Core"
    "${CMAKE_SOURCE_DIR}/references/UE4SS/imgui"
    "${CMAKE_SOURCE_DIR}/references/UE4SS/fmt/include"
    "${CMAKE_SOURCE_DIR}/references/UE4SS/textedit")
target_compile_features(UE4SS_SDK INTERFACE cxx_std_23)
target_compile_definitions(UE4SS_SDK INTERFACE UE_GAME UE_BUILD_SHIPPING PLATFORM_WINDOWS PLATFORM_MICROSOFT
    OVERRIDE_PLATFORM_HEADER_NAME=Windows UBT_COMPILED_PLATFORM=Win64 UNICODE _UNICODE WINVER=0x0A00 _WIN32_WINNT=0x0A00
    _SILENCE_CXX20_U8PATH_DEPRECATION_WARNING)
target_compile_options(UE4SS_SDK INTERFACE /Zc:preprocessor /utf-8)
