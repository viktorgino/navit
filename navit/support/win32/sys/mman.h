#ifndef _WIN32_MMAN_H_INCLUDED
#define	_WIN32_MMAN_H_INCLUDED

#include <stdint.h>

void * mmap_readonly_win32( const char* name, intptr_t* map_handle_ptr, intptr_t* map_file_ptr );
void mmap_unmap_win32( void* mem_ptr, intptr_t map_handle, intptr_t map_file );

#endif /* !_WIN32_MMAN_H_INCLUDED */

