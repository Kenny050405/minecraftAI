cmake_minimum_required(VERSION 3.20)
project(MinecraftLLM VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(MINECRAFT_LLM_ENABLE_BOTCRAFT "Enable optional Botcraft native Java protocol backend (requires external fetch)" OFF)
option(MINECRAFT_LLM_BUILD_TESTS "Build automated C++20 unit, integration, and benchmark tests" ON)

find_package(Threads REQUIRED)
find_package(SQLite3 REQUIRED)
find_package(CURL REQUIRED)
find_package(nlohmann_json REQUIRED)

add_library(minecraft_llm_lib STATIC
    src/core/Logger.cpp
    src/core/Config.cpp
    src/inference/TextOnlyGuard.cpp
    src/inference/QwenClient.cpp
    src/minecraft/KnowledgeBase.cpp
    src/networking/McProtocol.cpp
    src/networking/TcpBridgeConnection.cpp
    src/networking/TestWorldConnection.cpp
    src/perception/WorldPerception.cpp
    src/navigation/Pathfinder3D.cpp
    src/skills/ActionSchema.cpp
    src/skills/SkillEngine.cpp
    src/planning/TaskPlanner.cpp
    src/shared_knowledge/PrivacyFilter.cpp
    src/shared_knowledge/InjectionGuard.cpp
    src/shared_knowledge/SharedKnowledgeStore.cpp
    src/memory/PrivateMemoryStore.cpp
    src/conversation/IntentClassifier.cpp
    src/conversation/ConversationEngine.cpp
    src/execution/TaskOrchestrator.cpp
    src/ui/WebServer.cpp
)

target_include_directories(minecraft_llm_lib PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(minecraft_llm_lib PUBLIC
    Threads::Threads
    SQLite::SQLite3
    CURL::libcurl
    nlohmann_json::nlohmann_json
)

target_compile_options(minecraft_llm_lib PRIVATE
    -Wall -Wextra -Wpedantic
)

if(MINECRAFT_LLM_ENABLE_BOTCRAFT)
    target_compile_definitions(minecraft_llm_lib PUBLIC MINECRAFT_LLM_BOTCRAFT_ENABLED=1)
endif()

add_executable(minecraft_llm src/ui/main.cpp)
target_link_libraries(minecraft_llm PRIVATE minecraft_llm_lib)
target_compile_options(minecraft_llm PRIVATE -Wall -Wextra -Wpedantic)

if(MINECRAFT_LLM_BUILD_TESTS)
    enable_testing()
    add_executable(minecraft_llm_tests tests/test_suite.cpp)
    target_link_libraries(minecraft_llm_tests PRIVATE minecraft_llm_lib)
    target_compile_options(minecraft_llm_tests PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME MinecraftLLMFullSuite COMMAND minecraft_llm_tests
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
endif()
