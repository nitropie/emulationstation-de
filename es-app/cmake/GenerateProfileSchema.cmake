#  SPDX-License-Identifier: MIT
#
#  ES-DE Frontend
#  GenerateProfileSchema.cmake
#
#  Build-time generator for the embedded profile schema migration plan. It validates the ordered
#  numbered batch plan and writes a C++ header and source into the build tree. It fails on a
#  missing, duplicate, empty or misordered entry, an unlisted SQL file or an invalid batch name.
#
#  Invoked as:
#    cmake -DPLAN_MANIFEST=<plan.txt> -DSCHEMA_DIR=<dir> \
#          -DOUTPUT_HEADER=<generated.h> -DOUTPUT_SOURCE=<generated.cpp> \
#          -P GenerateProfileSchema.cmake

foreach(required_definition PLAN_MANIFEST SCHEMA_DIR OUTPUT_HEADER OUTPUT_SOURCE)
    if(NOT DEFINED ${required_definition} OR "${${required_definition}}" STREQUAL "")
        message(FATAL_ERROR "GenerateProfileSchema: ${required_definition} is not set")
    endif()
endforeach()

if(NOT EXISTS "${PLAN_MANIFEST}")
    message(FATAL_ERROR "profile schema plan is missing: ${PLAN_MANIFEST}")
endif()

file(READ "${PLAN_MANIFEST}" manifest_text)
string(REPLACE "\r\n" "\n" manifest_text "${manifest_text}")
string(REPLACE "\r" "\n" manifest_text "${manifest_text}")
# Protect semicolons in comment lines from CMake's list separator before splitting lines.
string(ASCII 31 manifest_unit_separator)
string(REPLACE ";" "${manifest_unit_separator}" manifest_text "${manifest_text}")
string(REPLACE "\n" ";" manifest_lines "${manifest_text}")

set(entries)
foreach(line IN LISTS manifest_lines)
    string(STRIP "${line}" line)
    if(line STREQUAL "" OR line MATCHES "^#")
        continue()
    endif()
    list(APPEND entries "${line}")
endforeach()

if(NOT entries)
    message(FATAL_ERROR "profile schema plan has no batches: ${PLAN_MANIFEST}")
endif()

set(seen_numbers)
set(seen_files)
set(batch_count 0)
set(source_entries "")
set(index 0)

foreach(entry IN LISTS entries)
    math(EXPR expected "${index} + 1")
    if(NOT entry MATCHES "^([0-9][0-9][0-9])_([A-Za-z0-9][A-Za-z0-9_.-]*)[.]sql$")
        message(FATAL_ERROR
                "profile schema plan entry '${entry}' is not a numbered NNN_name.sql batch")
    endif()
    set(number_text "${CMAKE_MATCH_1}")
    string(REGEX REPLACE "^0+" "" number_digits "${number_text}")
    if(number_digits STREQUAL "")
        set(number_digits "0")
    endif()
    math(EXPR number "${number_digits}")

    if(number IN_LIST seen_numbers OR entry IN_LIST seen_files)
        message(FATAL_ERROR "profile schema plan has duplicate batch '${entry}'")
    endif()
    if(NOT number EQUAL expected)
        message(FATAL_ERROR
                "profile schema plan is misordered or missing a batch at position ${expected}: "
                "expected ${expected}, found ${number_text} ('${entry}')")
    endif()
    list(APPEND seen_numbers "${number}")
    list(APPEND seen_files "${entry}")

    set(entry_path "${SCHEMA_DIR}/${entry}")
    if(NOT EXISTS "${entry_path}" OR IS_DIRECTORY "${entry_path}")
        message(FATAL_ERROR "profile schema batch '${entry}' is missing (${entry_path})")
    endif()
    file(READ "${entry_path}" batch_text)
    string(STRIP "${batch_text}" trimmed_batch)
    if(trimmed_batch STREQUAL "")
        message(FATAL_ERROR "profile schema batch '${entry}' is empty")
    endif()

    string(LENGTH "${batch_text}" batch_size)
    set(delimiter "ESDE_SQL")
    set(suffix 0)
    string(FIND "${batch_text}" ")${delimiter}\"" delimiter_found)
    while(NOT delimiter_found EQUAL -1)
        math(EXPR suffix "${suffix} + 1")
        set(delimiter "ESDE_SQL_${suffix}")
        string(FIND "${batch_text}" ")${delimiter}\"" delimiter_found)
    endwhile()

    string(APPEND source_entries
           "        {${number},\nR\"${delimiter}(${batch_text})${delimiter}\",\n         ${batch_size}},\n")
    math(EXPR index "${index} + 1")
    set(batch_count "${expected}")
endforeach()

file(GLOB discovered_sql_files LIST_DIRECTORIES false "${SCHEMA_DIR}/*.sql")
foreach(sql_path IN LISTS discovered_sql_files)
    get_filename_component(sql_name "${sql_path}" NAME)
    if(NOT sql_name IN_LIST seen_files)
        message(FATAL_ERROR "profile schema directory contains unlisted batch '${sql_name}'")
    endif()
endforeach()

if(NOT batch_count GREATER 0)
    message(FATAL_ERROR "profile schema plan has no batches: ${PLAN_MANIFEST}")
endif()

string(CONCAT header_text
    "//  SPDX-License-Identifier: MIT\n"
    "//\n"
    "//  ES-DE Frontend\n"
    "//  ProfileSchemaGenerated.h\n"
    "//\n"
    "//  Generated from es-app/src/profiles/schema/plan.txt by GenerateProfileSchema.cmake.\n"
    "//  Do not edit; edit the numbered SQL batches and the plan instead.\n"
    "\n"
    "#ifndef ES_APP_PROFILES_PROFILE_SCHEMA_GENERATED_H\n"
    "#define ES_APP_PROFILES_PROFILE_SCHEMA_GENERATED_H\n"
    "\n"
    "#include <cstddef>\n"
    "\n"
    "namespace ProfileSchema\n"
    "{\n"
    "    inline constexpr int kLatestVersion {${batch_count}};\n"
    "\n"
    "    struct SchemaBatch {\n"
    "        int targetVersion;\n"
    "        const char* sql;\n"
    "        std::size_t size;\n"
    "    };\n"
    "\n"
    "    extern const SchemaBatch kGeneratedBatches[];\n"
    "    inline constexpr std::size_t kGeneratedBatchCount {${batch_count}};\n"
    "} // namespace ProfileSchema\n"
    "\n"
    "#endif // ES_APP_PROFILES_PROFILE_SCHEMA_GENERATED_H\n")

string(CONCAT source_text
    "//  SPDX-License-Identifier: MIT\n"
    "//\n"
    "//  ES-DE Frontend\n"
    "//  ProfileSchemaGenerated.cpp\n"
    "//\n"
    "//  Generated from es-app/src/profiles/schema/plan.txt by GenerateProfileSchema.cmake.\n"
    "//  Do not edit; edit the numbered SQL batches and the plan instead.\n"
    "\n"
    "#include \"profiles/ProfileSchemaGenerated.h\"\n"
    "\n"
    "namespace ProfileSchema\n"
    "{\n"
    "    const SchemaBatch kGeneratedBatches[] {\n${source_entries}    };\n"
    "} // namespace ProfileSchema\n")

get_filename_component(output_header_dir "${OUTPUT_HEADER}" DIRECTORY)
get_filename_component(output_source_dir "${OUTPUT_SOURCE}" DIRECTORY)
file(MAKE_DIRECTORY "${output_header_dir}")
file(MAKE_DIRECTORY "${output_source_dir}")
file(WRITE "${OUTPUT_HEADER}" "${header_text}")
file(WRITE "${OUTPUT_SOURCE}" "${source_text}")
