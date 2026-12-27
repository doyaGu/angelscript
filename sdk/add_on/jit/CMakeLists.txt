cmake_minimum_required(VERSION 3.24)
project(angelscript_jit CXX)

# The JIT compiler generates machine code with AsmJit (zlib license), which is
# fetched at a pinned revision unless a local copy is pointed to with AS_JIT_ASMJIT_DIR.
set(AS_JIT_ASMJIT_DIR "" CACHE PATH "Path to a local AsmJit source tree (leave empty to download it)")
set(AS_JIT_ASMJIT_REPOSITORY "https://github.com/asmjit/asmjit.git" CACHE STRING "AsmJit git repository")
set(AS_JIT_ASMJIT_TAG "0d7f01052f2d3f6d6b9bb6714ef32bd7b80177eb" CACHE STRING "AsmJit git revision")
option(AS_JIT_LOGGING "Include support for logging the generated code (increases binary size)" ON)
set(AS_JIT_AOT_DIR "" CACHE PATH "Directory with the C++ code generated ahead of time by CJITCompiler::WriteAOTOutput to build into the library")

if(NOT TARGET asmjit::asmjit)
    set(ASMJIT_STATIC ON CACHE BOOL "" FORCE)
    set(ASMJIT_TEST OFF CACHE BOOL "" FORCE)
    set(ASMJIT_NO_FOREIGN ON CACHE BOOL "" FORCE)
    set(ASMJIT_NO_NATVIS ON CACHE BOOL "" FORCE)
    if(NOT AS_JIT_LOGGING)
        set(ASMJIT_NO_TEXT ON CACHE BOOL "" FORCE)
        set(ASMJIT_NO_LOGGING ON CACHE BOOL "" FORCE)
    endif()
    if(AS_JIT_ASMJIT_DIR)
        add_subdirectory(${AS_JIT_ASMJIT_DIR} asmjit EXCLUDE_FROM_ALL)
    else()
        include(FetchContent)
        FetchContent_Declare(asmjit
            GIT_REPOSITORY ${AS_JIT_ASMJIT_REPOSITORY}
            GIT_TAG        ${AS_JIT_ASMJIT_TAG}
            GIT_SHALLOW    OFF
            EXCLUDE_FROM_ALL)
        FetchContent_MakeAvailable(asmjit)
    endif()
endif()

# Reuse the engine library of an embedding project. When the JIT is configured
# directly, also add the bundled engine so that CMake-aware IDEs can open this
# directory as a complete project. Both targets then use the same configuration.
if(NOT ANGELSCRIPT_LIBRARY_NAME)
    set(ANGELSCRIPT_LIBRARY_NAME angelscript)
endif()
if(PROJECT_IS_TOP_LEVEL AND NOT TARGET ${ANGELSCRIPT_LIBRARY_NAME})
    add_subdirectory(../../angelscript/projects/cmake angelscript)
    if(NOT TARGET ${ANGELSCRIPT_LIBRARY_NAME} AND TARGET Angelscript)
        set(ANGELSCRIPT_LIBRARY_NAME Angelscript)
    endif()
endif()

add_library(angelscript_jit STATIC
    jit.h
    jit.cpp
    jit_aot.h
    jit_aot.cpp
    jit_aot_runtime.h
    jit_bytecode.h
    jit_bytecode.cpp
    jit_codegen.h
    jit_codegen.cpp
    jit_codegen_math.cpp
    jit_codegen_call.cpp
    jit_codegen_arch.cpp
    jit_call.h
    jit_call.cpp
    jit_cppgen.h
    jit_cppgen.cpp
    jit_memory.cpp
    jit_runtime.h
    jit_runtime.cpp
    jit_scriptarray.cpp
    jit_unwind.h
    jit_unwind.cpp
)
target_compile_features(angelscript_jit PUBLIC cxx_std_20)
target_include_directories(angelscript_jit
    PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}/../../angelscript/include
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../angelscript/source ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(angelscript_jit PUBLIC ${ANGELSCRIPT_LIBRARY_NAME} PRIVATE asmjit::asmjit)

# The generated code includes jit_aot_runtime.h, and the application gets its table
# for CJITCompiler::AddAOTFunctions with AS_JIT_AOT_TABLE
if(AS_JIT_AOT_DIR)
    file(GLOB AS_JIT_AOT_SOURCES CONFIGURE_DEPENDS ${AS_JIT_AOT_DIR}/*.cpp)
    target_sources(angelscript_jit PRIVATE ${AS_JIT_AOT_SOURCES})
    if(MSVC)
        set_source_files_properties(${AS_JIT_AOT_SOURCES} PROPERTIES COMPILE_OPTIONS /bigobj)
    endif()
    if(EXISTS ${AS_JIT_AOT_DIR}/jit_aot_functions.cpp)
        target_compile_definitions(angelscript_jit PUBLIC AS_JIT_AOT_TABLE)
    endif()
endif()
if(AS_NO_EXCEPTIONS)
    target_compile_definitions(angelscript_jit PRIVATE AS_NO_EXCEPTIONS)
endif()
if(NOT AS_JIT_LOGGING)
    target_compile_definitions(angelscript_jit PRIVATE AS_JIT_NO_LOGGING)
endif()
if(MSVC)
    target_compile_definitions(angelscript_jit PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
