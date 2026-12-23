cmake_minimum_required(VERSION 3.5)
project("domain_agent_unittest")

enable_testing()
include (GoogleTest)

# 테스트가 DomainAgent 의 내부 상태(env_path_, participant_ 등)를 직접 다룬다 —
# Initialize 없이 요청 처리만 보거나, DDS 엔티티를 테스트에서 정리하기 위해서다.
add_compile_options(-fno-access-control)

# 순수 함수(파싱·병합·요약), 파일/docker 헬퍼(가짜 docker), 요청 처리,
# DDS 경로(에이전트 자신의 participant 에 붙인 reader/writer)를 검증한다.
add_executable(${PROJECT_NAME}
    test_main.cpp
    DomainAgentFilesTest.cpp
    DomainAgentIoTest.cpp
    DomainAgentDdsTest.cpp
    ../domain_agent.cc
)

target_include_directories(${PROJECT_NAME} PRIVATE ..)

# Initialize 가 런타임에 읽는 std_msgs/String.idl 의 루트 (CI 도 소스 트리의 idl/ 을 마운트한다)
target_compile_definitions(${PROJECT_NAME} PRIVATE
    DOMAIN_AGENT_TEST_IDL_ROOT="${CMAKE_SOURCE_DIR}/idl"
)

target_link_libraries(${PROJECT_NAME} PRIVATE
    gtest
    pthread
    fastcdr
    fastdds
)

gtest_discover_tests (${PROJECT_NAME})

install ( TARGETS ${PROJECT_NAME}
    RUNTIME DESTINATION bin/unittest/domain_agent
)
