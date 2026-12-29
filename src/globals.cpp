// TODO(primordial): move this next to the crash logger - both open the same file by hand.
// NOTE(2026): the log path is resolved lazily from our own module address because DllMain has
//   no path argument and GetModuleFileNameA(NULL) returns csgo.exe, not the dll.

#include "primordial/globals.hpp"

#include <windows.h>
#include <cstdio>
#include <string>

namespace primordial
{
    // NOTE: no OutputDebugStringA here. DBG_PRINTEXCEPTION_C re-enters the veh and the stack
    //   dies before the message ever reaches a debugger. learned it the hard way.
    void log_console(const char* fmt, ...)
    {
        char buffer[1024];
        va_list args;
        va_start(args, fmt);
        _vsnprintf_s(buffer, sizeof(buffer), _TRUNCATE, fmt, args);
        va_end(args);

        // HACKHACK: static init inside the function because the ctor order across translation
        //   units is not guaranteed and DllMain may fire before any global constructor.
        static char log_path[MAX_PATH] = {};
        if (log_path[0] == '\0')
        {
            HMODULE self = nullptr;
            GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCSTR>(&log_console), &self);
            char path[MAX_PATH] = {};
            if (self)
                GetModuleFileNameA(self, path, MAX_PATH);
            std::string full(path);
            const std::size_t slash = full.find_last_of("\\/");
            full.resize(slash == std::string::npos ? 0 : slash + 1);
            full += "primordial.log";
            std::snprintf(log_path, sizeof(log_path), "%s", full.c_str());
        }

        if (log_path[0] != '\0')
        {
            // open/append/close per line: slow, but nothing stays locked when csgo crashes mid-write
            FILE* file = nullptr;
            if (fopen_s(&file, log_path, "a") == 0 && file)
            {
                std::fputs(buffer, file);
                std::fflush(file);
                std::fclose(file);
            }
        }
    }
} // namespace primordial
