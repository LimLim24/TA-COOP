# SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
# SPDX-License-Identifier: GPL-3.0-only

# Each test's TIMEOUT is measured on an optimised build. An unoptimised
# Debug build runs the same work several times slower, and the sanitizers
# slow it again, so set_tests_properties is wrapped: a TIMEOUT written as a
# whole number of seconds becomes that number times
# OA_CTEST_TIMEOUT_SCALE_DEBUG in the Debug configuration, and times
# OA_CTEST_TIMEOUT_SCALE in the others. With OA_SANITIZERS both are doubled.
# The choice is a generator expression, so a multi-configuration generator
# (Visual Studio, Xcode) picks the limit by the configuration ctest -C runs.
# A TIMEOUT that is already an expression or a variable's text that is not a
# whole number is left as written.
#
# A function, not a macro, for the reason cmake/OaOfflineAddTest.cmake
# gives: ARGV${n} keeps each argument whole, ENVIRONMENT lists included, and
# the original command is called with bracket arguments.

set(OA_CTEST_TIMEOUT_SCALE_DEBUG 4 CACHE STRING
  "Multiplies each test's TIMEOUT in the Debug configuration")
set(OA_CTEST_TIMEOUT_SCALE 1 CACHE STRING
  "Multiplies each test's TIMEOUT in the configurations other than Debug")
foreach(oa_scale_name OA_CTEST_TIMEOUT_SCALE_DEBUG OA_CTEST_TIMEOUT_SCALE)
  if(NOT "${${oa_scale_name}}" MATCHES "^[1-9][0-9]*$")
    message(FATAL_ERROR "${oa_scale_name} must be a whole number from 1, not '${${oa_scale_name}}'")
  endif()
endforeach()
set(oa_timeout_scale_debug ${OA_CTEST_TIMEOUT_SCALE_DEBUG})
set(oa_timeout_scale_other ${OA_CTEST_TIMEOUT_SCALE})
if(OA_SANITIZERS)
  math(EXPR oa_timeout_scale_debug "${oa_timeout_scale_debug} * 2")
  math(EXPR oa_timeout_scale_other "${oa_timeout_scale_other} * 2")
endif()

# Quotes one argument for cmake_language, semicolons included. The closing
# bracket is the first that neither the value nor the value's end followed
# by the bracket holds, so a value ending in ] (a regular expression's
# [0-9]) does not close it early.
function(_oa_timeout_bracket value out_var)
  string(LENGTH "${value}" oa_length)
  set(oa_n 0)
  while(TRUE)
    string(REPEAT "=" ${oa_n} oa_eq)
    set(oa_close "]${oa_eq}]")
    string(FIND "${value}${oa_close}" "${oa_close}" oa_at)
    if(oa_at EQUAL oa_length)
      set("${out_var}" "[${oa_eq}[${value}${oa_close}" PARENT_SCOPE)
      return()
    endif()
    math(EXPR oa_n "${oa_n} + 1")
  endwhile()
endfunction()

function(set_tests_properties)
  set(oa_code "_set_tests_properties(")
  set(oa_in_properties FALSE)
  set(oa_is_key TRUE)
  set(oa_scale_next FALSE)
  math(EXPR oa_last "${ARGC} - 1")
  foreach(oa_i RANGE 0 ${oa_last})
    set(oa_word "${ARGV${oa_i}}")
    if(oa_in_properties)
      if(oa_is_key)
        set(oa_scale_next FALSE)
        if(oa_word STREQUAL "TIMEOUT")
          set(oa_scale_next TRUE)
        endif()
        set(oa_is_key FALSE)
      else()
        if(oa_scale_next AND oa_word MATCHES "^[0-9]+$")
          math(EXPR oa_debug "${oa_word} * ${oa_timeout_scale_debug}")
          math(EXPR oa_other "${oa_word} * ${oa_timeout_scale_other}")
          set(oa_word "$<IF:$<CONFIG:Debug>,${oa_debug},${oa_other}>")
        endif()
        set(oa_is_key TRUE)
      endif()
    elseif(oa_word STREQUAL "PROPERTIES")
      set(oa_in_properties TRUE)
    endif()
    _oa_timeout_bracket("${oa_word}" oa_quoted)
    string(APPEND oa_code " ${oa_quoted}")
  endforeach()
  string(APPEND oa_code ")")
  cmake_language(EVAL CODE "${oa_code}")
endfunction()
