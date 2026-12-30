@echo off
rem Builds out\dinput8.dll and out\version.dll (same mod, two proxy names) with MSVC x64.
rem Needs NVIDIA's DLSS SDK (include + lib): set DLSS_SDK to its folder first.
setlocal
if not defined DLSS_SDK (
  echo Set DLSS_SDK to the DLSS SDK folder, e.g. set DLSS_SDK=C:\path\to\DLSS
  exit /b 1
)
if not exist "%DLSS_SDK%\include\nvsdk_ngx.h" (
  echo DLSS SDK not found at %DLSS_SDK%
  exit /b 1
)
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
fxc /nologo /T cs_5_0 /E main /O3 /Vn g_csPrepInputs /Fh build\prep_inputs_cs.h src\prep_inputs.hlsl >nul || exit /b 1
fxc /nologo /T cs_5_0 /E main /O3 /Vn g_csFinish /Fh build\finish_cs.h src\finish.hlsl >nul || exit /b 1
fxc /nologo /T cs_5_0 /E main /O3 /Vn g_csFinalPass /Fh build\final_cs.h src\final.hlsl >nul || exit /b 1
fxc /nologo /T cs_5_0 /E main /O3 /D SDR=1 /Vn g_csFinalPassSdr /Fh build\final_sdr_cs.h src\final.hlsl >nul || exit /b 1
fxc /nologo /T cs_5_0 /E main /O3 /Vn g_csOverlay /Fh build\overlay_cs.h src\overlay.hlsl >nul || exit /b 1
ml64 /nologo /c /Fobuild\thunks.obj src\thunks.asm || exit /b 1
cl /nologo /c /O2 /MT /W0 /GS- /Fobuild\ src\minhook\src\buffer.c src\minhook\src\hook.c src\minhook\src\trampoline.c src\minhook\src\hde\hde64.c || exit /b 1
cl /nologo /c /O2 /MT /EHsc /std:c++17 /W3 /GS- /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /I"%DLSS_SDK%\include" /Ibuild /Fobuild\dlssmod.obj src\dlssmod.cpp || exit /b 1
set MINHOOK=build\buffer.obj build\hook.obj build\trampoline.obj build\hde64.obj
set LIBS=kernel32.lib user32.lib dxguid.lib d3d11.lib advapi32.lib "%DLSS_SDK%\lib\Windows_x86_64\x64\nvsdk_ngx_s.lib"
link /nologo /DLL /OUT:out\dinput8.dll /DEF:src\dinput8.def /IMPLIB:build\dinput8.lib build\dlssmod.obj build\thunks.obj %MINHOOK% %LIBS% || exit /b 1
link /nologo /DLL /OUT:out\version.dll /DEF:src\version.def /IMPLIB:build\version.lib build\dlssmod.obj build\thunks.obj %MINHOOK% %LIBS% || exit /b 1
copy /y config\NFSHeatDLSS.ini out\ >nul
echo Built out\dinput8.dll and out\version.dll
