cmake_minimum_required(VERSION 3.24)
project(thps12_ap LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(APCPP_SOURCE_DIR "${CMAKE_SOURCE_DIR}/references/APCpp" CACHE PATH "Pinned randomcodegen/APCpp checkout")
if(NOT EXISTS "${APCPP_SOURCE_DIR}/jsoncpp/CMakeLists.txt")
    message(FATAL_ERROR "Fetch APCpp and its submodules first. See README.md.")
endif()
if(WIN32)
    find_package(Git REQUIRED)
    set(APCPP_ROOT_STORE_PATCH "${CMAKE_CURRENT_SOURCE_DIR}/client/patches/ixwebsocket-windows-root-store.patch")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${APCPP_ROOT_STORE_PATCH}")
    set(APCPP_APPLY_PATCH "${GIT_EXECUTABLE}" apply --directory=IXWebSocket --ignore-space-change)
    execute_process(COMMAND ${APCPP_APPLY_PATCH} --reverse --check "${APCPP_ROOT_STORE_PATCH}"
        WORKING_DIRECTORY "${APCPP_SOURCE_DIR}" RESULT_VARIABLE APCPP_PATCH_CHECK ERROR_QUIET)
    if(NOT APCPP_PATCH_CHECK STREQUAL "0")
        execute_process(COMMAND ${APCPP_APPLY_PATCH} "${APCPP_ROOT_STORE_PATCH}"
            WORKING_DIRECTORY "${APCPP_SOURCE_DIR}" COMMAND_ERROR_IS_FATAL ANY)
    endif()
endif()
set(BUNDLED_JSONCPP ON CACHE BOOL "" FORCE)
add_subdirectory("${APCPP_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/APCpp" EXCLUDE_FROM_ALL)
add_library(thps12_state STATIC client/src/state.cpp)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    tools/export_client_logic.py
    client/profiles/commerce.json
    worlds/thps12/data.py worlds/thps12/logic.py worlds/thps12/challenge_logic.py
    worlds/thps12/commerce.py worlds/thps12/career_catalog.json
    worlds/thps12/commerce_catalog.json worlds/thps12/mission_requirements.json
    worlds/thps12/location_logic.json worlds/thps12/challenge_logic.json
    worlds/thps12/skaters.json worlds/thps12/skater_stats.json
    worlds/thps12/challenge_categories.json worlds/thps12/starter_cosmetics.json)
execute_process(COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/export_client_logic.py"
    "${CMAKE_BINARY_DIR}/generated" COMMAND_ERROR_IS_FATAL ANY)
file(READ "${CMAKE_SOURCE_DIR}/worlds/thps12/skaters.json" SKATER_CATALOG_JSON)
file(READ "${CMAKE_SOURCE_DIR}/worlds/thps12/skater_stats.json" SKATER_STATS_JSON)
configure_file(client/include/thps12/skater_catalog.in.hpp generated/skater_catalog.hpp @ONLY)
file(READ "${CMAKE_SOURCE_DIR}/client/profiles/commerce.json" COMMERCE_CATALOG_JSON)
string(REPLACE "\n" ")commerce\"\nR\"commerce(" COMMERCE_CATALOG_JSON "${COMMERCE_CATALOG_JSON}")
configure_file(client/include/thps12/commerce_catalog.in.hpp generated/commerce_catalog.hpp @ONLY)
target_include_directories(thps12_state PRIVATE "${CMAKE_BINARY_DIR}/generated")
target_include_directories(thps12_state PUBLIC client/include "${APCPP_SOURCE_DIR}/jsoncpp/include")
target_link_libraries(thps12_state PUBLIC jsoncpp_static)
if(MSVC)
    target_compile_options(thps12_state PRIVATE /W4 /WX)
endif()
if(WIN32)
    if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
        message(FATAL_ERROR "THPS1+2 requires a 64-bit DLL")
    endif()
    add_library(thps12_ap SHARED client/src/runtime.cpp client/src/exports.cpp client/src/journal.cpp)
    target_compile_definitions(thps12_ap PRIVATE THPS12_AP_BUILD)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${APCPP_SOURCE_DIR}/Archipelago.h")
    file(STRINGS "${APCPP_SOURCE_DIR}/Archipelago.h" APCPP_RICH_MESSAGE_API REGEX "^void AP_SetRichMessageParts\\(")
    if(APCPP_RICH_MESSAGE_API)
        target_compile_definitions(thps12_ap PRIVATE THPS12_APCPP_RICH_MESSAGE_PARTS)
    endif()
    target_include_directories(thps12_ap PRIVATE "${APCPP_SOURCE_DIR}")
    target_link_libraries(thps12_ap PRIVATE thps12_state APCpp)
    if(MSVC)
        target_compile_options(thps12_ap PRIVATE /W4 /WX)
    endif()
    set(MINHOOK_SOURCE_DIR "${CMAKE_SOURCE_DIR}/references/MinHook" CACHE PATH "Pinned MinHook v1.3.4 checkout")
    if(NOT EXISTS "${MINHOOK_SOURCE_DIR}/CMakeLists.txt")
        message(FATAL_ERROR "Fetch MinHook v1.3.4 first. See README.md.")
    endif()
    add_subdirectory("${MINHOOK_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/MinHook" EXCLUDE_FROM_ALL)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        client/profiles/steam_12545762.json client/profiles/epic_1_1_3416770.json)
    file(READ "${CMAKE_SOURCE_DIR}/client/profiles/steam_12545762.json" STEAM_PROFILE_JSON)
    string(REPLACE "\n" ")profile\"\nR\"profile(" STEAM_PROFILE_JSON "${STEAM_PROFILE_JSON}")
    file(READ "${CMAKE_SOURCE_DIR}/client/profiles/epic_1_1_3416770.json" EPIC_PROFILE_JSON)
    string(REPLACE "\n" ")profile\"\nR\"profile(" EPIC_PROFILE_JSON "${EPIC_PROFILE_JSON}")
    configure_file(client/include/thps12/profile.in.hpp generated/profile.hpp @ONLY)
    add_library(thps12_adapter SHARED
        client/src/adapter.cpp client/src/unreal.cpp client/src/console.cpp
        client/src/console_input.cpp client/src/options.cpp client/src/missions.cpp
        client/src/gaps.cpp client/src/tricks.cpp client/src/parks.cpp client/src/stats.cpp
        client/src/filler.cpp client/src/commerce.cpp client/src/commerce_rewards.cpp
        client/src/sessions.cpp client/src/skaters.cpp)
    include(client/ue4ss/sdk.cmake)
    set(APCPP_RELEASE_SOURCE "${CMAKE_BINARY_DIR}/APCpp/$<CONFIG>/APCpp-source.zip")
    add_custom_command(OUTPUT "${APCPP_RELEASE_SOURCE}"
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/package_native.py"
            --snapshot-apcpp "${APCPP_SOURCE_DIR}" "$<TARGET_FILE:APCpp>" "${APCPP_RELEASE_SOURCE}"
        DEPENDS APCpp "${CMAKE_CURRENT_SOURCE_DIR}/tools/package_native.py"
        VERBATIM)
    add_custom_target(apcpp_release_source DEPENDS "${APCPP_RELEASE_SOURCE}")
    add_dependencies(thps12_ap apcpp_release_source)
    target_sources(thps12_adapter PRIVATE client/src/ue4ss_mod.cpp client/src/ue4ss_unreal.cpp)
    target_link_libraries(thps12_adapter PRIVATE UE4SS_SDK)
    set_target_properties(thps12_adapter PROPERTIES OUTPUT_NAME main)
    target_include_directories(thps12_adapter PRIVATE "${CMAKE_BINARY_DIR}/generated")
    target_link_libraries(thps12_adapter PRIVATE thps12_ap thps12_state minhook advapi32 bcrypt crypt32 shell32)
    target_compile_definitions(thps12_adapter PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    if(MSVC)
        # Steam and Proton can load an older MSVCP140.dll before loading the mod
        foreach(client_target APCpp ixwebsocket thps12_ap thps12_adapter)
            target_compile_definitions(${client_target} PRIVATE _DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR)
        endforeach()
        target_compile_options(thps12_adapter PRIVATE /W4 /WX /Zi)
        target_link_options(thps12_adapter PRIVATE /DEBUG:FULL /OPT:REF /OPT:ICF)
    endif()
endif()

include("${CMAKE_CURRENT_SOURCE_DIR}/local/tests/native/targets.cmake" OPTIONAL)
