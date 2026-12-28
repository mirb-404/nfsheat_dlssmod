@echo off
rem Builds out\dinput8.dll and out\version.dll (same probe, two proxy names) with MSVC x64.
setlocal
set "VCV="
for %%P in ("%ProgramFiles(x86)%\Microsoft Visual Studio\18\BuildTools" "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools" "%ProgramFiles%\Microsoft Visual Studio\2022\Community" "%ProgramFiles%\Microsoft Visual Studio\18\Community") do (
  if not defined VCV if exist "%%~P\VC\Auxiliary\Build\vcvars64.bat" set "VCV=%%~P\VC\Auxiliary\Build\vcvars64.bat"
)
if not defined VCV (
  echo MSVC vcvars64.bat not found
  exit /b 1
)
call "%VCV%" >nul || exit /b 1
cd /d "%~dp0"
if not exist build mkdir build
if not exist out mkdir out
ml64 /nologo /c /Fobuild\thunks.obj src\thunks.asm || exit /b 1
cl /nologo /c /O2 /MT /EHsc /std:c++17 /W3 /GS- /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /Fobuild\probe.obj src\probe.cpp || exit /b 1
set LIBS=kernel32.lib user32.lib dxguid.lib
link /nologo /DLL /OUT:out\dinput8.dll /DEF:src\dinput8.def /IMPLIB:build\dinput8.lib build\probe.obj build\thunks.obj %LIBS% || exit /b 1
link /nologo /DLL /OUT:out\version.dll /DEF:src\version.def /IMPLIB:build\version.lib build\probe.obj build\thunks.obj %LIBS% || exit /b 1
copy /y config\NFSHeatProbe.ini out\ >nul
echo Built out\dinput8.dll and out\version.dll
