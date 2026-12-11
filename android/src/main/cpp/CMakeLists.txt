cmake_minimum_required(VERSION 3.4.1)
project(AudioMixer)

# Build our own native library
add_library (
        sound
        SHARED
        bridge.cpp
        SampleSource.cpp
        SimpleMultiPlayer.cpp
        stream/FileInputStream.cpp
        wav/WavChunkHeader.cpp
        wav/WavFmtChunkHeader.cpp
        wav/WavRIFFChunkHeader.cpp
        wav/WavStreamReader.cpp
)

# Headers shared with iOS
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/../../../../cpp)

# Find the Oboe package
find_package (oboe REQUIRED CONFIG)

# Specify the libraries which our native library is dependent on, including Oboe
target_link_libraries(
        sound
        log
        oboe::oboe
)