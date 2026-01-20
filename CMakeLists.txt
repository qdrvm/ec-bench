cmake_minimum_required(VERSION 3.20)
project(ec_udp_prototype)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Поиск библиотеки nlohmann/json
find_package(nlohmann_json QUIET)
if(NOT nlohmann_json_FOUND)
    # Если библиотека не найдена, используем FetchContent
    include(FetchContent)
    FetchContent_Declare(
        json
        GIT_REPOSITORY https://github.com/nlohmann/json.git
        GIT_TAG v3.11.3
    )
    FetchContent_MakeAvailable(json)
endif()

# Добавляем библиотеку ec-cpp
add_library(ec-cpp STATIC
    external/ec-cpp/ec-cpp.cpp
)

target_include_directories(ec-cpp PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/external/ec-cpp/include
)

# Заголовочные файлы
set(HEADERS
    node.hpp
    result.hpp
    logger.hpp
    config.hpp
    net_data.hpp
    gossip_data.hpp
    network_message.hpp
    iinstance.hpp
    instance_context.hpp
    instance.hpp
    inetwork.hpp
    network.hpp
    idata_source.hpp
    data_source.hpp
    irouting.hpp
    routing.hpp
    idata_verifier.hpp
    data_verifier.hpp
)

# Основной исполняемый файл
add_executable(${PROJECT_NAME}
    main.cpp
    ${HEADERS}
)

target_link_libraries(${PROJECT_NAME}
    PRIVATE
    nlohmann_json::nlohmann_json
    ec-cpp
)

# Тесты
add_executable(${PROJECT_NAME}_tests
    tests.cpp
    ${HEADERS}
)

target_link_libraries(${PROJECT_NAME}_tests
    PRIVATE
    nlohmann_json::nlohmann_json
    ec-cpp
)

# Включаем поддержку корутин и оптимизации
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(${PROJECT_NAME} PRIVATE -Wall -Wextra -O2)
    target_compile_options(${PROJECT_NAME}_tests PRIVATE -Wall -Wextra -O2)
endif()

if(MSVC)
    target_compile_options(${PROJECT_NAME} PRIVATE /await /W4)
    target_compile_options(${PROJECT_NAME}_tests PRIVATE /await /W4)
endif()

# CTest интеграция
enable_testing()
add_test(NAME unit_tests COMMAND ${PROJECT_NAME}_tests)
