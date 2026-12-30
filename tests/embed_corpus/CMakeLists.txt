# A stand-in port for tests/embed_corpus_test.py: no renderer, no FFmpeg.
cmake_minimum_required(VERSION 3.20)
project(EmbedCorpusTest LANGUAGES C CXX)
set(PORTABLEKIT_RENDERER OFF CACHE BOOL "" FORCE)
set(PORTABLEKIT_FFMPEG OFF CACHE STRING "" FORCE)
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../.." portablekit)
portablekit_add_game(EmbedCorpusGame
    PROFILE_DIR "${TEST_PROFILE_DIR}"
    SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/profile.cpp")
