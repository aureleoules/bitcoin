# Copyright (c) 2023-present The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://opensource.org/license/mit/.

# Visual Studio generators ignore compiler launchers. With MSVC-like compilers,
# only objects built without /Zi can be cached, such as in the Release config.
if(NOT (MSVC AND CMAKE_GENERATOR MATCHES "^Visual Studio"))
  find_program(CCACHE_EXECUTABLE ccache)
  if(CCACHE_EXECUTABLE)
    execute_process(
      COMMAND readlink -f ${CMAKE_CXX_COMPILER}
      OUTPUT_VARIABLE compiler_resolved_link
      ERROR_QUIET
      OUTPUT_STRIP_TRAILING_WHITESPACE
    )
    if(CCACHE_EXECUTABLE STREQUAL compiler_resolved_link AND NOT WITH_CCACHE)
      list(APPEND configure_warnings
        "Disabling ccache was attempted using -DWITH_CCACHE=${WITH_CCACHE}, but ccache masquerades as the compiler."
      )
      set(WITH_CCACHE ON)
    elseif(WITH_CCACHE)
      list(APPEND CMAKE_C_COMPILER_LAUNCHER ${CCACHE_EXECUTABLE})
      list(APPEND CMAKE_CXX_COMPILER_LAUNCHER ${CCACHE_EXECUTABLE})
      # Since CMake 4.5, clang-cl writes gcc-style depfiles through /clang:
      # options, which ccache does not support. Use /showIncludes, as with MSVC.
      if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
        foreach(lang IN ITEMS C CXX)
          set(CMAKE_DEPFILE_FLAGS_${lang} "/showIncludes")
          set(CMAKE_${lang}_DEPFILE_FORMAT msvc)
        endforeach()
      endif()
    endif()
  else()
    set(WITH_CCACHE OFF)
  endif()
else()
  set(WITH_CCACHE OFF)
endif()

mark_as_advanced(CCACHE_EXECUTABLE)
