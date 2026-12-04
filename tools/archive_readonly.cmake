# The Switch port only needs libarchive's callback-based ZIP reader. Exclude
# disk extraction, writers, and other formats from the static target so it
# does not depend on POSIX APIs unavailable on Horizon OS.
function(qdnx_archive_readonly)
    if(NOT TARGET archive_static)
        message(FATAL_ERROR "Missing libarchive archive_static target")
    endif()
    get_target_property(files archive_static SOURCES)
    set(kept)
    foreach(source IN LISTS files)
        get_filename_component(unit "${source}" NAME)
        if(unit MATCHES "^archive_(write|read_disk|read_extract|read_open_file|read_support_filter_)" OR
           (unit MATCHES "^archive_read_support_format_" AND NOT unit STREQUAL "archive_read_support_format_zip.c"))
            continue()
        endif()
        list(APPEND kept "${source}")
    endforeach()
    set_property(TARGET archive_static PROPERTY SOURCES "${kept}")
endfunction()
cmake_language(DEFER CALL qdnx_archive_readonly)
