@echo off
setlocal
cd /d "%~dp0"
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars32.bat" >nul
if exist build rmdir /s /q build
mkdir build

set INC=/I src\include /I src\vendor\minhook /I src\vendor\include /I src\loader

echo [1/5] rc + c sources...
rc /nologo /fo build\image_data.res src\image_data.rc
if errorlevel 1 exit /b 1
cl /nologo /c /O2 /MT /TC /W0 /D_CRT_SECURE_NO_WARNINGS /I src\vendor\minhook /I src\include /I src\loader src\vendor\minhook\buffer.c src\vendor\minhook\hook.c src\vendor\minhook\trampoline.c src\vendor\minhook\hde\hde32.c src\vendor\minhook\hde\hde64.c src\raw\all_stubs.c /Fo:build\
if errorlevel 1 exit /b 2

echo [2/5] primordial c++ sources...
cl /nologo /c /O2 /MT /DNDEBUG /EHsc /std:c++17 /utf-8 /W3 /wd4244 /wd4305 /D_CRT_SECURE_NO_WARNINGS %INC% src\raw_image.cpp src\raw_thunk_slots.cpp src\raw_func0x_slots.cpp src\dllmain.cpp src\loader\ImportTable.cpp src\loader\InlinedImports.cpp src\image.cpp src\globals.cpp src\hooks.cpp /Fo:build\
if errorlevel 1 exit /b 3

echo [3/5] link dll...
link /nologo /DLL /MACHINE:X86 /OUT:build\primordial.dll /IMPLIB:build\primordial.lib /MAP:build\primordial.map /WHOLEARCHIVE:src\raw\all_cpp.lib build\*.obj build\image_data.res user32.lib gdi32.lib advapi32.lib ws2_32.lib
if errorlevel 1 exit /b 4

echo [4/5] injector...
cl /nologo /c /O2 /MT /EHsc /std:c++17 /W3 /D_CRT_SECURE_NO_WARNINGS src\injector\main.cpp /Fo:build\
if errorlevel 1 exit /b 5
link /nologo /SUBSYSTEM:CONSOLE /MACHINE:X86 /OUT:build\primordial_injector.exe build\main.obj
if errorlevel 1 exit /b 5

echo [5/5] OK: build\primordial.dll + build\primordial_injector.exe
endlocal
