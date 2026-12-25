@echo off
setlocal
echo Building SwitchSwapper.exe (Windows GUI)...

where cl >nul 2>nul
if %errorlevel%==0 (
    echo [MSVC] Compiling with cl.exe...
    cl /nologo /O2 /EHsc /std:c++17 switch_swapper.cpp /Fe:SwitchSwapper.exe /link /SUBSYSTEM:WINDOWS
    if %errorlevel%==0 (
        del /q switch_swapper.obj >nul 2>nul
        echo Done! Run SwitchSwapper.exe
        exit /b 0
    )
)

where g++ >nul 2>nul
if %errorlevel%==0 (
    echo [MinGW] Compiling with g++...
    g++ -O3 -std=c++17 -fno-exceptions -fno-rtti -mwindows -static -s switch_swapper.cpp -o SwitchSwapper.exe -lgdiplus -ldwmapi -lsetupapi -lwinmm -lshell32 -luser32 -lgdi32 -lole32
    if %errorlevel%==0 (
        echo Done! Run SwitchSwapper.exe
        exit /b 0
    )
)

echo [ERROR] Neither MSVC (cl.exe) nor MinGW (g++) was found in PATH.
echo Open "Developer Command Prompt for VS" or install MSYS2/MinGW-w64 and run build.bat again.
exit /b 1
