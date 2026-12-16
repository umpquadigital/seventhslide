// The watchdog over a test program's ending (shutdown_watchdog.hpp).
//
// It runs while the program's static objects are destroyed, and while any
// thread may be stuck holding a lock, so once armed it touches only what
// outlives them and takes as few locks as it can: its state is allocated once
// and never freed, it writes to stderr's file descriptor or handle (not
// through stdio), and it ends the program without running its teardown again
// (TerminateProcess, _Exit).

#include "shutdown_watchdog.hpp"

#include <QtGlobal>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <tlhelp32.h>
#else
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <thread>
#endif

namespace seventhslide::test {

namespace {

/// The exit code of a program the watchdog ends, as timeout(1)'s.
constexpr int k_exit_code = 124;
constexpr int k_default_seconds = 60;
/// A day: more is taken as a day.
constexpr int k_longest_seconds = 24 * 60 * 60;

/// Text built in place, cut short of its capacity: no allocation. The last
/// byte is kept for ``end_line``.
template <std::size_t N>
struct Text {
    char data[N];
    std::size_t size = 0;

    void add(const char* s)
    {
        for (; *s != '\0' && size + 1 < N; ++s) {
            data[size++] = *s;
        }
    }
    void add(char c)
    {
        if (size + 1 < N) {
            data[size++] = c;
        }
    }
    void end_line() { data[size++] = '\n'; }
    void add_decimal(std::uint64_t v)
    {
        char digits[20];
        int n = 0;
        do {
            digits[n++] = static_cast<char>('0' + v % 10);
            v /= 10;
        } while (v != 0);
        while (n > 0) {
            add(digits[--n]);
        }
    }
    void add_hex(std::uint64_t v)
    {
        add("0x");
        char digits[16];
        int n = 0;
        do {
            digits[n++] = "0123456789abcdef"[v % 16];
            v /= 16;
        } while (v != 0);
        while (n > 0) {
            add(digits[--n]);
        }
    }
};

void write_stderr(const char* data, std::size_t size)
{
#ifdef _WIN32
    const HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
    if (err == nullptr || err == INVALID_HANDLE_VALUE) {
        return;
    }
    DWORD written = 0;
    WriteFile(err, data, static_cast<DWORD>(size), &written, nullptr);
#else
    while (size > 0) {
        const ssize_t n = ::write(STDERR_FILENO, data, size);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            return;
        }
        data += n;
        size -= static_cast<std::size_t>(n);
    }
#endif
}

template <std::size_t N>
void write_stderr(const Text<N>& text)
{
    write_stderr(text.data, text.size);
}

#if defined(_WIN32) && (defined(_M_X64) || defined(__x86_64__))
#define SEVENTHSLIDE_WATCHDOG_STACKS 1
#endif

#ifdef SEVENTHSLIDE_WATCHDOG_STACKS

// Every thread's stack, Windows x64. The threads are suspended one at a
// time, and while one is, nothing here allocates: it may hold the heap's
// lock. What would take the loader lock (making a thread, looking up a
// module or a function) is done when the watchdog is armed, as a thread stuck
// in the program's teardown may hold that lock.

/// A module loaded when the watchdog was armed: where it is, and its name.
struct Module {
    std::uintptr_t base = 0;
    std::uintptr_t size = 0;
    char name[64] = {};
};

/// ntdll's NtQueryInformationThread, and what it fills for the two classes
/// used here: a thread's name (ThreadNameInformation, Windows 10 1607 and
/// later) into a buffer of ours, and where its TEB is.
using NtQueryInformationThreadFn = LONG(NTAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);
constexpr ULONG k_thread_basic_information = 0;
constexpr ULONG k_thread_name_information = 38;
struct CountedString {
    USHORT length;
    USHORT maximum_length;
    PWSTR buffer;
};
struct ThreadBasicInformation {
    LONG exit_status;
    PVOID teb;
    HANDLE client_process;
    HANDLE client_thread;
    ULONG_PTR affinity_mask;
    LONG priority;
    LONG base_priority;
};

constexpr int k_max_modules = 1024;
constexpr int k_max_frames = 48;

struct StackState {
    Module modules[k_max_modules];
    int module_count = 0;
    DWORD main_thread = 0;
    /// Set by the watchdog's thread when it starts.
    std::atomic<DWORD> watchdog_thread{0};
    /// Set by CreateThread, before the dump thread can be told to go.
    DWORD dump_thread = 0;
    /// Set when the watchdog fires; the dump thread waits for it.
    HANDLE go = nullptr;
    HANDLE dumper = nullptr;
    /// Set by the dump thread once it runs.
    HANDLE dumper_started = nullptr;
    NtQueryInformationThreadFn query_thread = nullptr;
};

StackState* g_stacks = nullptr;

void ascii(const wchar_t* in, std::size_t length, char* out, std::size_t capacity)
{
    std::size_t i = 0;
    for (; i < length && in[i] != L'\0' && i + 1 < capacity; ++i) {
        out[i] = (in[i] >= 0x20 && in[i] < 0x7f) ? static_cast<char>(in[i]) : '?';
    }
    out[i] = '\0';
}

void gather_modules(StackState& state)
{
    HANDLE snap = INVALID_HANDLE_VALUE;
    // It can fail for a moment while a module loads.
    for (int attempt = 0; attempt < 5 && snap == INVALID_HANDLE_VALUE; ++attempt) {
        snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, 0);
    }
    if (snap == INVALID_HANDLE_VALUE) {
        return;
    }
    MODULEENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Module32FirstW(snap, &entry); more && state.module_count < k_max_modules;
         more = Module32NextW(snap, &entry)) {
        Module& m = state.modules[state.module_count++];
        m.base = reinterpret_cast<std::uintptr_t>(entry.modBaseAddr);
        m.size = entry.modBaseSize;
        ascii(entry.szModule, MAX_MODULE_NAME32 + 1, m.name, sizeof(m.name));
    }
    CloseHandle(snap);
}

/// The start of the image mapped at ``address``, or 0 where none is: a
/// module may have come or gone since the list was taken. VirtualQuery asks
/// the kernel, and takes no lock of the loader's.
std::uintptr_t image_at(std::uintptr_t address)
{
    MEMORY_BASIC_INFORMATION info{};
    if (VirtualQuery(reinterpret_cast<const void*>(address), &info, sizeof(info)) != sizeof(info)
        || info.State != MEM_COMMIT || info.Type != MEM_IMAGE) {
        return 0;
    }
    return reinterpret_cast<std::uintptr_t>(info.AllocationBase);
}

/// The module ``address`` is in: from the list, or one loaded since, written
/// into ``later``; null outside any.
const Module* module_at(std::uintptr_t address, Module& later)
{
    const std::uintptr_t base = image_at(address);
    if (base == 0) {
        return nullptr;
    }
    for (int i = 0; i < g_stacks->module_count; ++i) {
        const Module& m = g_stacks->modules[i];
        if (m.base == base && address - m.base < m.size) {
            return &m;
        }
    }
    later.base = base;
    later.size = address - base + 1;
    const char name[] = "(a module loaded later)";
    static_assert(sizeof(name) <= sizeof(later.name));
    for (std::size_t i = 0; i < sizeof(name); ++i) {
        later.name[i] = name[i];
    }
    return &later;
}

/// The name the module exports nearest below ``rva``, and how far below; null
/// when it exports none there. Read from the module's export table in memory.
/// Only a hint: a function the module does not export takes the name of the
/// exported one before it.
const char* nearest_export(std::uintptr_t base, std::uint32_t rva, std::uint32_t* below)
{
    if (image_at(base) != base) {
        return nullptr;
    }
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) {
        return nullptr;
    }
    const auto* nt =
        reinterpret_cast<const IMAGE_NT_HEADERS*>(base + static_cast<std::uintptr_t>(dos->e_lfanew));
    const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (dir.VirtualAddress == 0 || dir.Size == 0) {
        return nullptr;
    }
    const auto* exports = reinterpret_cast<const IMAGE_EXPORT_DIRECTORY*>(base + dir.VirtualAddress);
    const auto* functions = reinterpret_cast<const DWORD*>(base + exports->AddressOfFunctions);
    const auto* names = reinterpret_cast<const DWORD*>(base + exports->AddressOfNames);
    const auto* ordinals = reinterpret_cast<const WORD*>(base + exports->AddressOfNameOrdinals);
    const char* best = nullptr;
    std::uint32_t best_rva = 0;
    for (DWORD i = 0; i < exports->NumberOfNames; ++i) {
        if (ordinals[i] >= exports->NumberOfFunctions) {
            continue;
        }
        const DWORD at = functions[ordinals[i]];
        // A forwarder's "address" is a string in the export table.
        if (at >= dir.VirtualAddress && at - dir.VirtualAddress < dir.Size) {
            continue;
        }
        if (at <= rva && (best == nullptr || at > best_rva)) {
            best = reinterpret_cast<const char*>(base + names[i]);
            best_rva = at;
        }
    }
    *below = rva - best_rva;
    return best;
}

/// Where ``thread``'s stack is, from its TEB; false when that cannot be read.
bool stack_bounds(HANDLE thread, std::uintptr_t* low, std::uintptr_t* high)
{
    ThreadBasicInformation basic{};
    if (g_stacks->query_thread == nullptr
        || g_stacks->query_thread(thread, k_thread_basic_information, &basic, sizeof(basic), nullptr) < 0
        || basic.teb == nullptr
        || reinterpret_cast<std::uintptr_t>(basic.client_process) != GetCurrentProcessId()) {
        return false;
    }
    NT_TIB tib{};
    SIZE_T got = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), basic.teb, &tib, sizeof(tib), &got) || got != sizeof(tib)) {
        return false;
    }
    *low = reinterpret_cast<std::uintptr_t>(tib.StackLimit);
    *high = reinterpret_cast<std::uintptr_t>(tib.StackBase);
    return *low < *high;
}

/// The return addresses on ``thread``'s stack, from where it is now, while
/// it is suspended. The walk stays in the thread's stack and in the modules
/// known: code with no unwind data (hand-written assembly, JIT code) ends it.
int walk(HANDLE thread, std::uint64_t (&pcs)[k_max_frames])
{
    if (SuspendThread(thread) == static_cast<DWORD>(-1)) {
        return 0;
    }
    // Once suspended: its stack may have grown meanwhile.
    std::uintptr_t low = 0;
    std::uintptr_t high = 0;
    CONTEXT context{};
    context.ContextFlags = CONTEXT_FULL;
    int n = 0;
    if (stack_bounds(thread, &low, &high) && GetThreadContext(thread, &context)) {
        while (n < k_max_frames && context.Rip != 0) {
            pcs[n++] = context.Rip;
            if (image_at(static_cast<std::uintptr_t>(context.Rip)) == 0 || context.Rsp < low
                || context.Rsp >= high) {
                break;
            }
            DWORD64 image_base = 0;
            PRUNTIME_FUNCTION function = RtlLookupFunctionEntry(context.Rip, &image_base, nullptr);
            if (function == nullptr) {
                // A leaf function: its return address is on top of the stack.
                if (high - context.Rsp < sizeof(DWORD64)) {
                    break;
                }
                context.Rip = *reinterpret_cast<const DWORD64*>(context.Rsp);
                context.Rsp += sizeof(DWORD64);
                continue;
            }
            PVOID handler_data = nullptr;
            DWORD64 establisher = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, image_base, context.Rip, function, &context,
                             &handler_data, &establisher, nullptr);
        }
    }
    ResumeThread(thread);
    return n;
}

void dump_thread(DWORD id)
{
    HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION,
                               FALSE, id);
    if (thread == nullptr) {
        return;
    }
    Text<512> head;
    head.add("  thread ");
    head.add_decimal(id);
    if (id == g_stacks->main_thread) {
        head.add(" (main)");
    }
    // Qt and mpv name their threads.
    alignas(CountedString) unsigned char name_buffer[sizeof(CountedString) + 256];
    if (g_stacks->query_thread != nullptr
        && g_stacks->query_thread(thread, k_thread_name_information, name_buffer, sizeof(name_buffer),
                                  nullptr)
               >= 0) {
        const auto* name = reinterpret_cast<const CountedString*>(name_buffer);
        if (name->buffer != nullptr && name->length > 0) {
            char text[128];
            ascii(name->buffer, name->length / sizeof(wchar_t), text, sizeof(text));
            head.add(" \"");
            head.add(text);
            head.add('"');
        }
    }
    head.add(':');
    head.end_line();
    write_stderr(head);

    std::uint64_t pcs[k_max_frames];
    const int count = walk(thread, pcs);
    CloseHandle(thread);
    for (int i = 0; i < count; ++i) {
        Text<512> line;
        line.add("    ");
        Module later;
        const Module* m = module_at(static_cast<std::uintptr_t>(pcs[i]), later);
        if (m == nullptr) {
            line.add_hex(pcs[i]);
        } else {
            const auto offset = static_cast<std::uint32_t>(pcs[i] - m->base);
            line.add(m->name);
            line.add('+');
            line.add_hex(offset);
            std::uint32_t below = 0;
            if (const char* name = nearest_export(m->base, offset, &below)) {
                line.add("  (");
                line.add(name);
                line.add('+');
                line.add_hex(below);
                line.add(')');
            }
        }
        line.end_line();
        write_stderr(line);
    }
}

DWORD WINAPI dump_threads(LPVOID)
{
    SetEvent(g_stacks->dumper_started);
    WaitForSingleObject(g_stacks->go, INFINITE);
    Text<160> head;
    head.add("Threads, each frame as module+offset (nearest export in brackets):");
    head.end_line();
    write_stderr(head);
    // The main thread first: it is the one not ending.
    dump_thread(g_stacks->main_thread);
    const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) {
        return 0;
    }
    const DWORD process = GetCurrentProcessId();
    THREADENTRY32 entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Thread32First(snap, &entry); more; more = Thread32Next(snap, &entry)) {
        const DWORD id = entry.th32ThreadID;
        if (entry.th32OwnerProcessID != process || id == g_stacks->dump_thread
            || id == g_stacks->main_thread || id == g_stacks->watchdog_thread.load()) {
            continue;
        }
        dump_thread(id);
    }
    CloseHandle(snap);
    return 0;
}

/// A fault in the stack walk ends the program as the watchdog would have,
/// rather than as a crash with its dialog and report. The dump thread raises
/// nothing on purpose, so any exception on it is one.
LONG WINAPI dump_fault(EXCEPTION_POINTERS*)
{
    if (g_stacks->dump_thread != GetCurrentThreadId()) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    Text<64> note;
    note.add("(the stack walk failed here)");
    note.end_line();
    write_stderr(note);
    TerminateProcess(GetCurrentProcess(), k_exit_code);
    return EXCEPTION_CONTINUE_SEARCH;
}

void arm_stacks()
{
    auto* stacks = new StackState;
    stacks->main_thread = GetCurrentThreadId();
    if (const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll")) {
        // Through void (*)(), which GCC's -Wcast-function-type lets pass.
        stacks->query_thread = reinterpret_cast<NtQueryInformationThreadFn>(
            reinterpret_cast<void (*)()>(GetProcAddress(ntdll, "NtQueryInformationThread")));
    }
    gather_modules(*stacks);
    stacks->go = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    stacks->dumper_started = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_stacks = stacks;
    if (stacks->go != nullptr && stacks->dumper_started != nullptr) {
        // Made now, waiting: making a thread when the watchdog fires would
        // need the loader lock.
        stacks->dumper =
            CreateThread(nullptr, 256 * 1024, dump_threads, nullptr, 0, &stacks->dump_thread);
    }
    if (stacks->dumper != nullptr) {
        AddVectoredExceptionHandler(1, dump_fault);
        // A thread's start takes the loader lock: until it has run, a hang
        // that holds the lock would keep it from ever starting.
        WaitForSingleObject(stacks->dumper_started, 5'000);
    }
}

void dump_stacks()
{
    if (g_stacks->dumper == nullptr) {
        return;
    }
    SetEvent(g_stacks->go);
    // Should a stack not come, the program still ends.
    WaitForSingleObject(g_stacks->dumper, 15'000);
}

#endif  // SEVENTHSLIDE_WATCHDOG_STACKS

/// What the message says, set once when armed.
struct Watch {
    Text<1024> program;
    int seconds = k_default_seconds;
    int tests_result = 0;
};

Watch* g_watch = nullptr;
std::atomic<int> g_step{static_cast<int>(ShutdownStep::ClosingApplication)};

[[noreturn]] void fire()
{
    Text<2048> message;
    message.add("\nShutdown watchdog: ");
    if (g_watch->program.size == 0) {
        message.add("the test program");
    }
    for (std::size_t i = 0; i < g_watch->program.size; ++i) {
        message.add(g_watch->program.data[i]);
    }
    message.add(" did not end within ");
    message.add_decimal(static_cast<std::uint64_t>(g_watch->seconds));
    message.add(" s of its tests' end (");
    if (g_watch->tests_result == 0) {
        message.add("they passed");
    } else {
        message.add("Catch2 returned ");
        message.add_decimal(static_cast<std::uint64_t>(static_cast<unsigned>(g_watch->tests_result)));
    }
    message.add("). It was ");
    switch (static_cast<ShutdownStep>(g_step.load())) {
    case ShutdownStep::ClosingApplication:
        message.add("deleting the Qt application, which waits for Qt's thread pools, mpv's cores "
                    "and streams' encoder probes");
        break;
    case ShutdownStep::Exiting:
        message.add("returning from main(): destroying static objects, running exit handlers");
        break;
    }
    message.add(". It is ended with exit code ");
    message.add_decimal(k_exit_code);
    message.add('.');
    message.end_line();
    write_stderr(message);

#ifdef _WIN32
#ifdef SEVENTHSLIDE_WATCHDOG_STACKS
    dump_stacks();
#endif
    // Not ExitProcess (nor _Exit, which calls it): that runs every DLL's
    // teardown, under the loader lock the main thread may hold.
    TerminateProcess(GetCurrentProcess(), k_exit_code);
#endif
    std::_Exit(k_exit_code);
}

#ifdef _WIN32
DWORD WINAPI watch_thread(LPVOID started)
{
#ifdef SEVENTHSLIDE_WATCHDOG_STACKS
    g_stacks->watchdog_thread.store(GetCurrentThreadId());
#endif
    SetEvent(static_cast<HANDLE>(started));
    Sleep(static_cast<DWORD>(g_watch->seconds) * 1000);
    fire();
}

/// What the program ends with, once main() is returning it.
std::atomic<bool> g_ending{false};
std::atomic<int> g_result{0};

void end_program()
{
    if (!g_ending.load()) {
        return;  // exit() was called from elsewhere: it goes on as it would.
    }
    // What the C runtime would write out after this. The C++ streams hold
    // nothing back from it.
    (void)std::fflush(nullptr);
    TerminateProcess(GetCurrentProcess(), static_cast<UINT>(g_result.load()));
}

/// Registered before any static object of the program is made, so it runs
/// after the last of them is destroyed.
[[gnu::constructor(101)]] void end_program_last()
{
    (void)std::atexit(end_program);
}
#endif

}  // namespace

void arm_shutdown_watchdog(int argc, const char* const* argv, int tests_result)
{
    bool set = false;
    const int seconds = qEnvironmentVariableIntValue("SEVENTHSLIDE_TEST_SHUTDOWN_SECONDS", &set);
    if (set && seconds == 0) {
        return;
    }
    // Never freed: the watchdog reads it while static objects are destroyed.
    auto* watch = new Watch;
    watch->seconds = set && seconds > 0 ? std::min(seconds, k_longest_seconds) : k_default_seconds;
    watch->tests_result = tests_result;
    if (argc > 0 && argv[0] != nullptr) {
        // The program's own name, without its folder.
        const char* name = argv[0];
        for (const char* p = argv[0]; *p != '\0'; ++p) {
            if (*p == '/' || *p == '\\') {
                name = p + 1;
            }
        }
        watch->program.add(name);
    }
    // What it was asked to run: ctest names one test.
    for (int i = 1; i < argc; ++i) {
        watch->program.add(" \"");
        watch->program.add(argv[i]);
        watch->program.add('"');
    }
    g_watch = watch;

#ifdef _WIN32
#ifdef SEVENTHSLIDE_WATCHDOG_STACKS
    arm_stacks();
#endif
    // Never closed: the thread may set it at any time.
    HANDLE started = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (HANDLE thread = CreateThread(nullptr, 64 * 1024, watch_thread, started,
                                     STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr)) {
        CloseHandle(thread);
        // As for the dump thread: started before the program's teardown.
        if (started != nullptr) {
            WaitForSingleObject(started, 5'000);
        }
    }
#else
    try {
        std::thread([] {
            std::this_thread::sleep_for(std::chrono::seconds(g_watch->seconds));
            fire();
        }).detach();
    } catch (...) {
        // No thread to spare: the program ends unwatched, as before.
    }
#endif
}

void enter_shutdown_step(ShutdownStep step)
{
    g_step.store(static_cast<int>(step));
}

void end_before_dll_teardown([[maybe_unused]] int result)
{
#ifdef _WIN32
    g_result.store(result);
    g_ending.store(true);
#endif
}

}  // namespace seventhslide::test
