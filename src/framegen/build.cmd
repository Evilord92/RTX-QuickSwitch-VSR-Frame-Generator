@echo off
setlocal
set "VSI="
for /f "usebackq tokens=*" %%D in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSI=%%D"
if not defined VSI exit /b 1
call "%VSI%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
set "SRC=%~dp0"
set "TMPBUILD=%SRC%..\..\build\obj"
if not exist "%TMPBUILD%" mkdir "%TMPBUILD%" || exit /b 1
pushd "%TMPBUILD%" || exit /b 1
set "FXC=%WindowsSdkVerBinPath%x64\fxc.exe"
"%FXC%" /nologo /T vs_5_0 /E Fullscreen /Fh vs.h /Vn vs "%SRC%flow.hlsl" || exit /b 1
for %%E in (Estimate MotionAtPixel BlitFrame) do (
  "%FXC%" /nologo /T ps_5_0 /E %%E /Fh %%E.h /Vn %%E "%SRC%flow.hlsl" || exit /b 1
)
cl /nologo /EHsc /std:c++17 /O2 /MT /W4 /utf-8 /DUNICODE /D_UNICODE /I. /I"%SRC%..\..\build\sdk" "%SRC%FrameGen.cpp" /link "/out:%SRC%..\..\build\FrameGen.exe" "%SRC%..\..\build\sdk\nvsdk_ngx_s.lib" d3d11.lib dxgi.lib dwmapi.lib windowsapp.lib user32.lib winmm.lib || exit /b 1
popd
exit /b 0

