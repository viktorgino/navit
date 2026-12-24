# SQLite, see README.md
add_library(navit_sqlite STATIC sqlite3.c sqlite3.h)
set_target_properties(
    navit_sqlite
    PROPERTIES AUTOMOC OFF
               AUTOUIC OFF
               AUTORCC OFF
               # Qt or the system can bring another SQLite into the process. Without this, Linux and Android would use
               # one
               # of them for both.
               C_VISIBILITY_PRESET hidden
               POSITION_INDEPENDENT_CODE ON)
if(NOT CMAKE_C_COMPILER_LAUNCHER AND CMAKE_CXX_COMPILER_LAUNCHER)
    # It needs more than a minute, and it never changes: also use ccache if only the one for C++ was set
    set_target_properties(navit_sqlite PROPERTIES C_COMPILER_LAUNCHER "${CMAKE_CXX_COMPILER_LAUNCHER}")
endif()
target_compile_options(navit_sqlite PRIVATE $<IF:$<C_COMPILER_ID:MSVC>,/w,-w>)
target_compile_definitions(
    navit_sqlite
    PRIVATE # The words of the index
            SQLITE_ENABLE_FTS5
            # Each thread has its own connection, so they need no locks. What they share is still protected.
            SQLITE_THREADSAFE=2
            # What a file that somebody made on purpose could use, and the index doesn't need
            SQLITE_OMIT_LOAD_EXTENSION
            SQLITE_OMIT_JSON
            SQLITE_TRUSTED_SCHEMA=0
            # Old features. One of them is a size for the cache that is taken from the file, however large it is.
            SQLITE_OMIT_DEPRECATED
            SQLITE_OMIT_SHARED_CACHE
            # A text in double quotes that is no name is an error, and not a string
            SQLITE_DQS=0
            # The file isn't mapped to the memory: if the SD card fails that would be a crash, and not an error
            SQLITE_MAX_MMAP_SIZE=0
            # Never write to the disk
            SQLITE_TEMP_STORE=3
            # The limits of the format for a value and for a statement. Other files can't be attached.
            SQLITE_MAX_LENGTH=4000000
            SQLITE_MAX_SQL_LENGTH=100000
            SQLITE_MAX_ATTACHED=0
            # Tables and indexes, the format has about 20
            SQLITE_MAX_SCHEMA=1000
            # No threads of its own for sorting
            SQLITE_MAX_WORKER_THREADS=0
            # Pages that a connection keeps, in KiB
            SQLITE_DEFAULT_CACHE_SIZE=-1000
            # For all connections together, in bytes. A search needs less than 2 MB, so this is for damaged files and
            # for far too many connections. The query that asks for more ends then, whichever file it belongs to, and
            # the rest of Navit has enough memory.
            SQLITE_MAX_MEMORY=67108864)
if(TARGET Threads::Threads)
    target_link_libraries(navit_sqlite PRIVATE Threads::Threads)
endif()
# As a header of the system, its macros have casts in the style of C
target_include_directories(navit_sqlite SYSTEM INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
