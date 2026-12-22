#pragma once

#include <cstdint>

/**
 * @brief Counts the memory that is allocated with malloc() and new by all libraries of the program, also Qt
 *
 * Works on Windows and with glibc, but not together with the sanitizers for addresses, threads and memory.
 */
namespace Allocations {

struct Count {
    int64_t calls = 0;
    int64_t bytes = 0;
};

/** @brief Start to count what this thread allocates, @return `false` if that isn't possible */
bool start();
/** @brief Stop to count, @return What was allocated since start() */
Count stop();

}  // namespace Allocations
