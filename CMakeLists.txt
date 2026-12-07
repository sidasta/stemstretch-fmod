cmake_minimum_required(VERSION 3.20)
project(stemstretch_fmod C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(MSVC)
	# Static runtime: the plug-in DLL needs no Visual C++ redistributable.
	set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
	add_compile_options(/W4 /permissive- /utf-8)
endif()

# The FMOD 2.04 headers (fmod.h, fmod_dsp.h, ...). The plug-in itself needs only these;
# FMOD loads it and hands it every function it uses, so it links nothing from FMOD.
set(FMOD_API_DIR "" CACHE PATH "Folder holding fmod.h, fmod_dsp.h and the Studio headers")
# Import libraries for the test harness only (fmod_vc.lib, fmodstudio_vc.lib on Windows).
set(FMOD_LIB_DIR "" CACHE PATH "Folder holding the FMOD Core and Studio import libraries (harness only)")
if(NOT FMOD_API_DIR)
	message(FATAL_ERROR "Set FMOD_API_DIR to the folder with fmod_dsp.h (e.g. the UE plug-in's Source/FMODStudio/Public/FMOD)")
endif()

# stb_vorbis (public domain, third_party/stb_vorbis): the Ogg Vorbis decoder, compiled as C on
# its own with its warnings off.
set(STB_VORBIS third_party/stb_vorbis/stb_vorbis.c)
set_source_files_properties(${STB_VORBIS} PROPERTIES
	COMPILE_DEFINITIONS "STB_VORBIS_NO_STDIO;STB_VORBIS_NO_PUSHDATA_API"
	COMPILE_OPTIONS "$<$<C_COMPILER_ID:MSVC>:/W0>")

add_library(stemstretch SHARED src/plugin.cpp src/stretch_engine.cpp src/source_audio.cpp src/vorbis_stream.cpp ${STB_VORBIS})
target_include_directories(stemstretch PRIVATE src ${FMOD_API_DIR})
set_target_properties(stemstretch PROPERTIES PREFIX "")

if(FMOD_LIB_DIR)
	add_executable(harness harness/harness.cpp)
	target_include_directories(harness PRIVATE ${FMOD_API_DIR})
	target_link_directories(harness PRIVATE ${FMOD_LIB_DIR})
	target_link_libraries(harness PRIVATE fmod_vc fmodstudio_vc)
endif()
