# Find the SQLite embedded database library.
#
# Sets the usual variables expected for find_package scripts:
#
# Looks for both the include files (via pkgconfig) and the shared library.
#
# SQLITE3_INCLUDE_DIRS - header location
# SQLITE3_LIBRARIES - library to link against
# SQLITE3_FOUND - true if SQLite was found.

include(FindPkgMacros)

if(NOT WIN32)
    find_package(PkgConfig)
    pkg_check_modules(SQLITE3 REQUIRED sqlite3)
    # Set the full path to the library instead of just 'sqlite3'.
    set(SQLITE3_LIBRARIES ${SQLITE3_LINK_LIBRARIES})
endif(NOT WIN32)

find_library(SQLITE3_LIBRARY sqlite3)

if(NOT SQLITE3_LIBRARY)
    message(FATAL_ERROR "libsqlite3 library not found!")
endif()

# Support the REQUIRED and QUIET arguments, and set SQLITE3_FOUND if found.
include(FindPackageHandleStandardArgs)

find_package_handle_standard_args(SQLite3 DEFAULT_MSG SQLITE3_LIBRARY SQLITE3_INCLUDE_DIRS)
