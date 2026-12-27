#include "core/crash_handler.h"

#include <atomic>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

#ifdef _WIN32
#include <io.h>
#include <windows.h>
#else
#include <unistd.h>
#if __has_include(<execinfo.h>)
#include <execinfo.h>
#define HAVE_BACKTRACE 1
#endif
#endif

namespace {
constexpr int max_frames = 64;
constexpr int stderr_file = 2;
std::atomic<int> log_file = -1;
std::atomic<bool> is_enabled = false;
std::atomic_flag is_written; /**< Aborting can end up here a second time */
std::atomic<CrashHandler::Repair> the_repair = nullptr;

void write_text(const char *text) {
    for (const int file : {stderr_file, log_file.load()}) {
        if (file < 0) continue;
#ifdef _WIN32
        _write(file, text, static_cast<unsigned>(strlen(text)));
#else
        [[maybe_unused]] const ssize_t written = write(file, text, strlen(text));
#endif
    }
}

/** Write a line like "text 0x12" without functions that could need memory */
void write_number(const char *text, uintptr_t value) {
    char buffer[2 + 2 * sizeof(value) + 2];
    char *p = buffer + sizeof(buffer);
    *--p = '\0';
    *--p = '\n';
    do {
        *--p = "0123456789abcdef"[value & 15];
        value >>= 4;
    } while (value);
    *--p = 'x';
    *--p = '0';
    write_text(text);
    write_text(p);
}
}  // namespace

#ifdef _WIN32

static void write_frame(uintptr_t address) {
    HMODULE module = nullptr;
    char path[MAX_PATH] = "";
    GetModuleHandleExA(
        GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCSTR>(address), &module);
    if (module) GetModuleFileNameA(module, path, sizeof(path) - 1);
    const char *name = strrchr(path, '\\');
    write_text("  ");
    write_text(name ? name + 1 : path);
    write_number(" +", address - reinterpret_cast<uintptr_t>(module));
}

static void write_backtrace(CONTEXT context) {
#ifdef __x86_64__
    for (int i = 0; i < max_frames && context.Rip; i++) {
        write_frame(context.Rip);
        DWORD64 base = 0;
        if (RUNTIME_FUNCTION *function = RtlLookupFunctionEntry(context.Rip, &base, nullptr)) {
            void *data = nullptr;
            DWORD64 frame = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, context.Rip, function, &context, &data, &frame, nullptr);
        }
        else {
            /* a function that doesn't call anything, or a call of an invalid address */
            context.Rip = *reinterpret_cast<const DWORD64 *>(context.Rsp);
            context.Rsp += sizeof(DWORD64);
        }
    }
#else
    void *frames[max_frames];
    const int count = CaptureStackBackTrace(0, max_frames, frames, nullptr);
    for (int i = 0; i < count; i++) write_frame(reinterpret_cast<uintptr_t>(frames[i]));
#endif
}

static LONG WINAPI handle_exception(EXCEPTION_POINTERS *exception) {
    if (!is_written.test_and_set()) {
        write_number("Navit crashed, exception ", exception->ExceptionRecord->ExceptionCode);
        write_backtrace(*exception->ContextRecord);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

void CrashHandler::writeBacktrace() {
    if (!is_enabled || is_written.test_and_set()) return;
    write_text("Navit was aborted\n");
    CONTEXT context;
    RtlCaptureContext(&context);
    write_backtrace(context);
}

static void handle_abort(int) { CrashHandler::writeBacktrace(); }

void CrashHandler::setEnabled(bool enabled) {
    is_enabled = enabled;
    SetUnhandledExceptionFilter(enabled ? handle_exception : nullptr);
    signal(SIGABRT, enabled ? handle_abort : SIG_DFL);
}

/** Is called before all other handlers, for each exception of any thread */
static LONG WINAPI handle_first(EXCEPTION_POINTERS *exception) {
    const EXCEPTION_RECORD &record = *exception->ExceptionRecord;
    /* the second one is for a thread that reads the file while another one repairs it */
    if ((record.ExceptionCode != static_cast<DWORD>(EXCEPTION_IN_PAGE_ERROR) &&
         record.ExceptionCode != static_cast<DWORD>(EXCEPTION_ACCESS_VIOLATION)) ||
        record.NumberParameters < 2 || record.ExceptionInformation[0] != EXCEPTION_READ_FAULT)
        return EXCEPTION_CONTINUE_SEARCH;
    return the_repair.load()(record.ExceptionInformation[1]) ? EXCEPTION_CONTINUE_EXECUTION : EXCEPTION_CONTINUE_SEARCH;
}

void CrashHandler::setRepair(Repair repair) {
    if (!the_repair.exchange(repair)) AddVectoredExceptionHandler(1, handle_first);
}

#else

static constexpr int crash_signals[] = {SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT};

static void write_frames() {
#ifdef HAVE_BACKTRACE
    void *frames[max_frames];
    const int count = backtrace(frames, max_frames);
    for (const int file : {stderr_file, log_file.load()}) {
        if (file >= 0) backtrace_symbols_fd(frames, count, file);
    }
#endif
}

void CrashHandler::writeBacktrace() {
    if (!is_enabled || is_written.test_and_set()) return;
    write_text("Navit was aborted\n");
    write_frames();
}

static void handle_signal(int number) {
    if (!is_written.test_and_set()) {
        write_number("Navit crashed, signal ", number);
        write_frames();
    }
    /* the original handler is active again, so that this can create a core dump */
    raise(number);
}

/** Of the signal for mapped files, for the crashes that can't be repaired */
static struct sigaction action_after_repair;

static void handle_bus_error(int number, siginfo_t *info, void *) {
    const CrashHandler::Repair repair = the_repair.load();
    /* not if another program has sent the signal */
    if (repair && info->si_code > 0 && repair(reinterpret_cast<std::uintptr_t>(info->si_addr))) return;
    /* what caused it is done again after this, with the other handler */
    sigaction(number, &action_after_repair, nullptr);
    if (info->si_code <= 0) raise(number);
}

void CrashHandler::setRepair(Repair repair) {
    if (the_repair.exchange(repair)) return;
    struct sigaction action{};
    action.sa_sigaction = handle_bus_error;
    action.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_NODEFER;
    sigemptyset(&action.sa_mask);
    sigaction(SIGBUS, &action, &action_after_repair);
}

void CrashHandler::setEnabled(bool enabled) {
    is_enabled = enabled;
    if (enabled) {
        /* the normal stack can't be used if it is full */
        static char stack_memory[64 * 1024];
        stack_t stack{};
        stack.ss_sp = stack_memory;
        stack.ss_size = sizeof(stack_memory);
        sigaltstack(&stack, nullptr);
#ifdef HAVE_BACKTRACE
        /* the first call loads a library, which can't be done by a signal handler */
        void *frame;
        backtrace(&frame, 1);
#endif
    }
    struct sigaction action{};
    action.sa_handler = enabled ? handle_signal : SIG_DFL;
    action.sa_flags = enabled ? SA_ONSTACK | SA_RESETHAND | SA_NODEFER : 0;
    sigemptyset(&action.sa_mask);
    for (const int number : crash_signals) {
        if (number == SIGBUS && the_repair.load())
            action_after_repair = action;
        else
            sigaction(number, &action, nullptr);
    }
}

#endif

void CrashHandler::setLogFile(int file) { log_file = file; }
