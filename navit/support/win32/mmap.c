#include <windows.h>
#include <stdint.h>
#include "sys/mman.h"

void * mmap_readonly_win32( const char* name, intptr_t* map_handle_ptr, intptr_t* map_file_ptr )
{
    void * mapped_ptr = NULL;
#if defined(__CEGCC__)

    wchar_t filename[MultiByteToWideChar(CP_ACP, MB_PRECOMPOSED, name, strlen(name), 0, 0)];
    MultiByteToWideChar(CP_ACP, MB_PRECOMPOSED, name, strlen(name), filename, wcslen(filename)) ;

    HANDLE hFile = CreateFileW (filename, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
#else
    HANDLE hFile = CreateFileA (name, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
#endif
    *map_file_ptr = (intptr_t)hFile;
    *map_handle_ptr = 0;

    if ( hFile != INVALID_HANDLE_VALUE )
    {
        HANDLE hMapping = CreateFileMappingA( hFile, NULL, PAGE_READONLY, 0, 0, NULL);
        if ( hMapping != NULL )
        {
            mapped_ptr = MapViewOfFile(hMapping, FILE_MAP_READ, 0 , 0, 0 );
            *map_handle_ptr = (intptr_t)hMapping;
        }
    }

    return mapped_ptr;
}

void mmap_unmap_win32( void* mem_ptr, intptr_t map_handle, intptr_t map_file )
{
    if ( mem_ptr != NULL )
    {
        UnmapViewOfFile( mem_ptr );
    }
    if ( map_handle != 0)
    {
        CloseHandle( (HANDLE)map_handle );
    }
    if ( map_file != 0 && (HANDLE)map_file != INVALID_HANDLE_VALUE )
    {
        CloseHandle( (HANDLE)map_file );
    }
}
