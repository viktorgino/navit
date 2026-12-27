#pragma once

#include <cstdint>

/**
 * @brief Writes a backtrace to the standard error output and the log file if the program crashes
 *
 * Only functions that can be used in a signal handler are used for that. The lines have the name of the module and the
 * offset, `addr2line` or a debugger can get the source line of them.
 */
namespace CrashHandler {

void setEnabled(bool enabled);

/** Write where the program is, for errors that stop it without a signal. Does nothing if the handler isn't enabled. */
void writeBacktrace();

/** Set the file descriptor of the log file, -1 if there is none */
void setLogFile(int file);

/** Makes the memory at an address readable again. Has to be as careful as a signal handler. */
using Repair = bool (*)(std::uintptr_t address);

/**
 * @brief Ask a function first when the content of a mapped file can't be read, see MappedFile
 *
 * The program goes on if it returns `true`, otherwise it crashes as usual. Doesn't depend on setEnabled(). There is
 * only one function, setting it again does nothing.
 */
void setRepair(Repair repair);

}  // namespace CrashHandler
