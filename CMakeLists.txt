cmake_minimum_required(VERSION 3.16)

if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()

project(AnchorLogistic LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    add_compile_options(/utf-8 /EHsc)
endif()

if(WIN32)
    add_compile_definitions(WIN32_LEAN_AND_MEAN NOMINMAX)
endif()

option(ENABLE_COVERAGE "Build project code with gcov coverage instrumentation" OFF)
if(ENABLE_COVERAGE)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        message(FATAL_ERROR "Coverage requires GCC or Clang")
    endif()
    if(NOT BUILD_TESTING AND DEFINED BUILD_TESTING)
        message(FATAL_ERROR "Coverage requires BUILD_TESTING=ON")
    endif()
endif()

if(APPLE)
    list(APPEND CMAKE_PREFIX_PATH /opt/homebrew /usr/local)
endif()

find_package(Threads REQUIRED)
find_package(SQLite3 REQUIRED)

find_package(OpenSSL REQUIRED)

include(FetchContent)
find_package(glfw3 REQUIRED)
find_package(OpenGL REQUIRED)

set(IMGUI_BUILD_DEMO_WINDOWS OFF CACHE BOOL "" FORCE)
set(IMGUI_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
    imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG v1.91.5
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(imgui)

# PNG-декодер для тайлов мини-карты (фиксированная версия stb).
FetchContent_Declare(stb
    URL https://codeload.github.com/nothings/stb/tar.gz/6b5799bae8a1fe3792691ef4b72ae26434c3e799
    URL_HASH SHA256=87e9ecd2d2e0cb8fa35bf5a93ea6ca3999595ea4f0a4738ed1aac0a34cbd4da9
    TIMEOUT 60
)
FetchContent_MakeAvailable(stb)

if(TARGET SQLite3::SQLite3)
    set(SQLITE3_TARGET SQLite3::SQLite3)
else()
    set(SQLITE3_TARGET SQLite::SQLite3)
endif()

add_library(anchor_core STATIC
    src/database.cpp
    src/database_clients.cpp
    src/database_couriers.cpp
    src/database_orders.cpp
    src/database_vehicles.cpp
    src/database_warehouse.cpp
    src/database_ship24.cpp
    src/events.cpp
    src/models.cpp
    src/LogisticService.cpp
    src/GeocodingService.cpp
    src/AddressSuggestions.cpp
    src/RoutingService.cpp
    src/RouteMap.cpp
    src/Ship24Client.cpp
    src/Ship24Service.cpp
)

target_include_directories(anchor_core
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
    SYSTEM PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)
target_compile_definitions(anchor_core PRIVATE CPPHTTPLIB_OPENSSL_SUPPORT)
# cpp-httplib использует функции OpenSSL, помеченные устаревшими в OpenSSL 4.
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(anchor_core PRIVATE -Wno-deprecated-declarations)
endif()
target_link_libraries(anchor_core PUBLIC
    ${SQLITE3_TARGET}
    Threads::Threads
    OpenSSL::SSL
    OpenSSL::Crypto
)


if(WIN32)
    target_link_libraries(anchor_core PUBLIC ws2_32 crypt32)
endif()

add_library(imgui_ui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp
)

target_include_directories(imgui_ui PUBLIC
    ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/backends
)

target_link_libraries(imgui_ui PUBLIC
    glfw
    OpenGL::GL
)

add_executable(anchor_logistic
    src/main.cpp
    src/ImGuiApp.cpp
    src/RouteMapView.cpp
)
target_include_directories(anchor_logistic PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_include_directories(anchor_logistic SYSTEM PRIVATE ${stb_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
target_compile_definitions(anchor_logistic PRIVATE CPPHTTPLIB_OPENSSL_SUPPORT)
target_link_libraries(anchor_logistic PRIVATE
    anchor_core
    imgui_ui
)

if(ENABLE_COVERAGE)
    target_compile_options(anchor_core PRIVATE --coverage -O0 -g)
    target_link_options(anchor_core INTERFACE --coverage)
endif()

include(CTest)

if(BUILD_TESTING)
    find_package(Catch2 3 QUIET)

    if(Catch2_FOUND)
        include(Catch)

        add_executable(anchor_tests
            test/test_database.cpp
            test/test_service.cpp
            test/test_simulation.cpp
            test/test_events.cpp
            test/test_geocoding.cpp
            test/test_http_services.cpp
            test/test_warehouse.cpp
            test/test_route_map.cpp
            test/test_ship24.cpp
        )
        target_include_directories(anchor_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/test)
        target_include_directories(anchor_tests SYSTEM PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
        target_compile_definitions(anchor_tests PRIVATE CPPHTTPLIB_OPENSSL_SUPPORT)
        target_link_libraries(anchor_tests PRIVATE anchor_core Catch2::Catch2WithMain)
        catch_discover_tests(anchor_tests)
    else()
        if(ENABLE_COVERAGE)
            message(FATAL_ERROR "Coverage requires Catch2 3: tests must not be skipped")
        endif()
        message(WARNING "Catch2 3 не найден: тесты отключены "
                        "(brew install catch2)")
    endif()
endif()
