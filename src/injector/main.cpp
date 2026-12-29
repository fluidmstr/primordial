// TODO(injector): argv parsing is "argv[1] or look next to the exe". no flags, no gui, no fucks given.
// NOTE(2026): order of operations is the whole trick. start this BEFORE csgo, it waits for the
//   process to appear and immediately reserves 0x40000000..0x41219000 while the game is still
//   tiny (fresh process has that range free), then waits for engine/client/shaderapidx9 + 6s
//   for the main menu and LoadLibraryW's primordial.dll.
//   DO NOT RENAME primordial.dll: find_dll() looks for that exact name next to the injector (or
//   in cwd), then falls back to LoadLibraryW on the given path. renamed dll = "not found".
//   late injection into an already running game loses the race against the game heap ->
//   "0x40000000 is busy ... start the injector BEFORE the game".

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>
#include <cstdio>
#include <string>

static const unsigned int kImageBase = 0x40000000u;      // same base the dump is bound to
static const unsigned int kImageSize = 0x1219000u;       // image size, keep in sync with raw_image.hpp

static bool file_exists(const wchar_t* p)
{
    DWORD a = GetFileAttributesW(p);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

// NOTE: search order: <exe dir>\primordial.dll first, then .\primordial.dll in cwd.
//   the name is hardcoded on purpose, see the header. if someone renamed the dll they can still
//   pass the full path as argv[1].
static bool find_dll(std::wstring& out)
{
    wchar_t exe[MAX_PATH] = {};
    DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (n)
    {
        std::wstring dir(exe, n);
        size_t slash = dir.find_last_of(L"\\/");
        if (slash != std::wstring::npos)
        {
            std::wstring p = dir.substr(0, slash + 1) + L"primordial.dll";
            if (file_exists(p.c_str()))
            {
                out = p;
                return true;
            }
        }
    }
    if (file_exists(L"primordial.dll"))
    {
        out = L"primordial.dll";
        return true;
    }
    return false;
}

// HACKHACK: there is no "wait for process" api on windows. 25ms poll of a Toolhelp snapshot is
//   fast enough to win the 0x40000000 race: the game does not touch that range until the heap
//   grows past ~1GB of committed memory, tens of seconds after launch.
static DWORD find_csgo()
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return 0;
    PROCESSENTRY32W pe = {};
    pe.dwSize = sizeof(pe);
    DWORD pid = 0;
    if (Process32FirstW(snap, &pe))
    {
        do
        {
            if (_wcsicmp(pe.szExeFile, L"csgo.exe") == 0)
            {
                pid = pe.th32ProcessID;
                break;
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return pid;
}

static bool has_module(DWORD pid, const wchar_t* name)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snap == INVALID_HANDLE_VALUE)
        return false;
    MODULEENTRY32W me = {};
    me.dwSize = sizeof(me);
    bool found = false;
    if (Module32FirstW(snap, &me))
    {
        do
        {
            if (_wcsicmp(me.szModule, name) == 0)
            {
                found = true;
                break;
            }
        } while (Module32NextW(snap, &me));
    }
    CloseHandle(snap);
    return found;
}

// NOTE: distinguishes "VirtualAllocEx failed because something already lives at 0x40000000"
//   (report error 487 in use, exit 2) from other failures (keep going, dll tries to map itself).
static bool region_busy(HANDLE h, unsigned int addr, size_t size)
{
    MEMORY_BASIC_INFORMATION mbi = {};
    if (!VirtualQueryEx(h, reinterpret_cast<LPCVOID>(static_cast<uintptr_t>(addr)), &mbi, sizeof(mbi)))
        return false;
    if (mbi.State == MEM_FREE)
        return false;
    uintptr_t a = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
    uintptr_t e = a + mbi.RegionSize;
    return a < static_cast<uintptr_t>(addr) + size && e > addr;
}

int wmain(int argc, wchar_t** argv)
{
    SetConsoleOutputCP(CP_UTF8);
    printf("primordial injector\n");

    std::wstring dll;
    if (argc > 1 && argv[1][0])
        dll = argv[1];
    else if (!find_dll(dll))
    {
        printf("primordial.dll not found (put it next to the injector, do not rename it)\n");
        return 1;
    }
    wchar_t full[MAX_PATH * 2] = {};
    if (GetFullPathNameW(dll.c_str(), MAX_PATH * 2, full, nullptr))
        dll = full;
    wprintf(L"dll: %ls\n", dll.c_str());

    printf("waiting for csgo.exe ... (start the game now)\n");
    fflush(stdout);
    DWORD pid = 0;
    while (!(pid = find_csgo()))
        Sleep(25);
    printf("csgo.exe pid=%lu\n", pid);
    fflush(stdout);

    HANDLE h = OpenProcess(PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ |
                               PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | SYNCHRONIZE,
                           FALSE, pid);
    if (!h)
    {
        printf("OpenProcess failed (%lu)\n", GetLastError());
        return 1;
    }

    // NOTE(2026): THE reservation. RWX, commit+reserve, exact 0x1219000 bytes at 0x40000000.
    //   raw_image_init() sees this pre-reserved mapping (VirtualQuery: MEM_COMMIT, base
    //   0x40000000, RWX) and copies the embedded image on top of it. without this the game heap
    //   grabs 0x40000000 first and vmprotect's base-bound VM section cannot run from anywhere else.
    void* reserve = VirtualAllocEx(h, reinterpret_cast<LPVOID>(static_cast<uintptr_t>(kImageBase)),
                                   kImageSize, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (reserve)
    {
        printf("reserved 0x%08X..0x%08X\n", kImageBase, kImageBase + kImageSize);
    }
    else
    {
        DWORD e = GetLastError();
        if (region_busy(h, kImageBase, kImageSize))
        {
            printf("0x40000000 is busy in csgo.exe (%lu) - too late, start the injector BEFORE the game\n", e);
            CloseHandle(h);
            return 2;
        }
        printf("reserve failed (%lu), continuing - dll will try to map itself\n", e);
    }
    fflush(stdout);

    printf("waiting for game modules ...");
    fflush(stdout);
    for (;;)
    {
        if (WaitForSingleObject(h, 0) == WAIT_OBJECT_0)
        {
            printf("\ncsgo.exe exited\n");
            CloseHandle(h);
            return 1;
        }
        // NOTE: engine + client + shaderapidx9 loaded = the game is far enough that the dll's
        //   module table lookups (GetModuleHandleA in raw_image/loader tables) will all resolve.
        if (has_module(pid, L"engine.dll") && has_module(pid, L"client.dll") &&
            has_module(pid, L"shaderapidx9.dll"))
            break;
        Sleep(100);
    }
    printf(" ready\n");

    // FIXME: magic 6s. the vminit does its own interface lookup; injecting before the main menu
    //   exists makes some of those modules not loaded yet (panorama, localize). never made it
    //   dynamic because 6s always worked and moving it earlier always crashed.
    Sleep(6000);

    SIZE_T bytes = (dll.size() + 1) * sizeof(wchar_t);
    void* remote = VirtualAllocEx(h, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote)
    {
        printf("VirtualAllocEx(dll path) failed (%lu)\n", GetLastError());
        CloseHandle(h);
        return 1;
    }
    if (!WriteProcessMemory(h, remote, dll.c_str(), bytes, nullptr))
    {
        printf("WriteProcessMemory failed (%lu)\n", GetLastError());
        CloseHandle(h);
        return 1;
    }
    LPTHREAD_START_ROUTINE loadlib = reinterpret_cast<LPTHREAD_START_ROUTINE>(
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW"));
    HANDLE th = CreateRemoteThread(h, nullptr, 0, loadlib, remote, 0, nullptr);
    if (!th)
    {
        printf("CreateRemoteThread failed (%lu)\n", GetLastError());
        CloseHandle(h);
        return 1;
    }
    printf("injecting ...\n");
    fflush(stdout);
    DWORD wr = WaitForSingleObject(th, 60000);
    DWORD mod = 0;
    if (wr == WAIT_OBJECT_0)
        GetExitCodeThread(th, &mod);
    CloseHandle(th);
    VirtualFreeEx(h, remote, 0, MEM_RELEASE);
    if (!mod)
    {
        // NOTE: LoadLibraryW returning 0 means DllMain returned FALSE or the dll failed to load
        //   (wrong bitness, missing import, ...). the primordial.log next to the dll has the rest.
        printf("LoadLibraryW returned 0 - check primordial.log next to the dll\n");
        CloseHandle(h);
        return 1;
    }
    printf("dll loaded, module base 0x%08X\n", mod);
    Sleep(2500);
    DWORD ex = 0;
    if (GetExitCodeProcess(h, &ex) && ex == STILL_ACTIVE)
        printf("csgo.exe alive, done\n");
    else
        printf("csgo.exe exited after injection\n");
    CloseHandle(h);
    return 0;
}
