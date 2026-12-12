@echo off
rem usage: build.bat [debug]
setlocal
cd /d "%~dp0"

where cl >nul 2>nul
if errorlevel 1 (
    for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath`) do set "VSDIR=%%i"
)
if defined VSDIR call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul
where cl >nul 2>nul
if errorlevel 1 (
    echo cl.exe not found
    exit /b 1
)

if "%1"=="debug" (
    set "OPT=/Od /Zi /Fd:build\server.pdb"
) else (
    set "OPT=/O2"
)

if not exist build mkdir build
cl /nologo /std:c++17 /EHsc /W3 /utf-8 /D_CRT_SECURE_NO_WARNINGS %OPT% /Fo:build\ /Fe:build\server.exe ^
   main.cpp server.cpp client_conn.cpp journal_conn.cpp util.cpp ws2_32.lib
