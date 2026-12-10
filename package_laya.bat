@echo off
rem Zhiyi IME installer: builds x64 + x86 with Visual Studio and packages with NSIS (RELEASING.md).
rem   package_laya.bat                 full installer into out\ (or ZHIYI_OUTPUT_DIR)
rem   package_laya.bat --skip-nsis     only prepare dist\ (NSIS not needed)
rem   package_laya.bat --preflight     only download the dependencies and check the tools against
rem                                    scripts\toolchain.lock.json (the release workflow's first step)
rem Extra arguments are passed to scripts\package.py (python scripts\package.py --help).
rem Environment, all optional (the release workflow sets ZHIYI_VCVARS_VER=14.44, ZHIYI_TOOLSET=v143):
rem   VS_PATH                  Visual Studio folder (default: the newest with C++ tools, by vswhere)
rem   VS_GENERATOR             CMake generator (default: the one of that Visual Studio)
rem   ZHIYI_VCVARS_VER         MSVC tools version for vcvarsall.bat -vcvars_ver (default: its default)
rem   ZHIYI_TOOLSET            CMake toolset, -T (default: the Visual Studio's default)
rem   ZHIYI_VC_REDIST_VERSION  VC runtime folder to ship (default: scripts\toolchain.lock.json)
rem   NSIS_DIR                 folder of makensis.exe (default: NSIS 3.13 from scripts\fetch_deps.py)
rem   ZHIYI_OUTPUT_DIR         installer folder (default: out\)
rem A maintainer's own values can go in package_laya.local.bat next to this file (not in git).
rem Keep this file ASCII-only with CRLF line endings.
setlocal
set "NoDefaultCurrentDirectoryInExePath="
if exist "%~dp0package_laya.local.bat" call "%~dp0package_laya.local.bat"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if defined VS_PATH goto have_vs
if not exist "%VSWHERE%" goto no_vswhere
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS_PATH=%%i"
:have_vs
if not defined VS_PATH goto no_vs
if defined VS_GENERATOR goto have_generator
if not exist "%VSWHERE%" goto no_generator
set "VS_MAJOR="
for /f "usebackq tokens=1 delims=." %%i in (`call "%VSWHERE%" -path "%VS_PATH%" -property installationVersion`) do set "VS_MAJOR=%%i"
if "%VS_MAJOR%"=="17" set "VS_GENERATOR=Visual Studio 17 2022"
if "%VS_MAJOR%"=="18" set "VS_GENERATOR=Visual Studio 18 2026"
if not defined VS_GENERATOR goto no_generator
:have_generator
set "VCVARS_VER_ARG="
if defined ZHIYI_VCVARS_VER set "VCVARS_VER_ARG=-vcvars_ver=%ZHIYI_VCVARS_VER%"
set "PATH=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer;%PATH%"
call "%VS_PATH%\VC\Auxiliary\Build\vcvarsall.bat" x64 %VCVARS_VER_ARG% >nul || exit /b 1
set "PATH=%VS_PATH%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;%PATH%"
echo Visual Studio: %VS_PATH% (%VS_GENERATOR%; MSVC tools in this shell %VCToolsVersion%; CMake toolset "%ZHIYI_TOOLSET%")

python "%~dp0scripts\fetch_deps.py" || exit /b 1
set "MAKENSIS=%~dp0tools-cache\nsis-3.13\makensis.exe"
if defined NSIS_DIR set "MAKENSIS=%NSIS_DIR%\makensis.exe"
if /i "%~1"=="--preflight" goto preflight
python "%~dp0scripts\package.py" --generator "%VS_GENERATOR%" --platform x64 --toolset "%ZHIYI_TOOLSET%" --makensis "%MAKENSIS%" %* || exit /b 1
exit /b 0

:preflight
python "%~dp0scripts\toolchain_info.py" preflight --strict --makensis "%MAKENSIS%"
exit /b %ERRORLEVEL%

:no_vswhere
echo package_laya.bat: vswhere.exe not found; set VS_PATH to the Visual Studio folder 1>&2
exit /b 1
:no_vs
echo package_laya.bat: no Visual Studio with the C++ tools found; set VS_PATH 1>&2
exit /b 1
:no_generator
echo package_laya.bat: cannot tell the CMake generator for %VS_PATH%; set VS_GENERATOR 1>&2
exit /b 1
