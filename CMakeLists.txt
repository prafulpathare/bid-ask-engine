cmake_minimum_required(VERSION 3.16)
project(bid_ask_streamer CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Boost 1.74 REQUIRED)          # Asio + Beast are header-only
find_package(OpenSSL REQUIRED)
find_package(Protobuf REQUIRED)
find_package(nlohmann_json REQUIRED)
find_package(Threads REQUIRED)

protobuf_generate_cpp(PROTO_SRCS PROTO_HDRS MarketDataFeedV3.proto)

add_executable(bid_ask_streamer main.cpp win_certs.cpp ${PROTO_SRCS} ${PROTO_HDRS})
target_include_directories(bid_ask_streamer PRIVATE ${CMAKE_CURRENT_BINARY_DIR} ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(bid_ask_streamer PRIVATE
  Boost::headers
  OpenSSL::SSL OpenSSL::Crypto
  protobuf::libprotobuf
  nlohmann_json::nlohmann_json
  Threads::Threads)

if(WIN32)
  target_compile_definitions(bid_ask_streamer PRIVATE
    _WIN32_WINNT=0x0A00 WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
  target_link_libraries(bid_ask_streamer PRIVATE ws2_32 mswsock crypt32)
endif()
if(MSVC)
  target_compile_options(bid_ask_streamer PRIVATE /bigobj /utf-8 /EHsc)
endif()
