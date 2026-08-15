@echo off
setlocal
cd /d "%~dp0"
if not exist dist mkdir dist
if not exist build mkdir build

where cl >nul 2>&1
if %errorlevel%==0 goto :msvc

where gcc >nul 2>&1
if %errorlevel%==0 goto :mingw

echo Need MSVC (cl) or MinGW (gcc) in PATH.
exit /b 1

:msvc
rc /nologo /fo build\ucom.res src\ucom.rc
cl /nologo /O1 /utf-8 /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /D_WIN32_WINNT=0x0601 /W3 /MT ^
  src\ucom.c src\serial.c /Fe:dist\UCom.exe /link /SUBSYSTEM:WINDOWS build\ucom.res ^
  user32.lib gdi32.lib comdlg32.lib comctl32.lib advapi32.lib shell32.lib
del /q ucom.obj serial.obj 2>nul
goto :done

:mingw
windres -I src src\ucom.rc -O coff -o build\ucom.res
gcc -Os -s -municode -mwindows -fno-ident -ffunction-sections -fdata-sections ^
  -finput-charset=UTF-8 -DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN -D_WIN32_WINNT=0x0601 ^
  -o dist\UCom.exe src\ucom.c src\serial.c build\ucom.res ^
  -static -static-libgcc -Wl,--gc-sections -lcomdlg32 -lcomctl32 -lgdi32 -luser32 -ladvapi32 -lshell32

:done
if exist dist\UCom.exe (
  echo Built dist\UCom.exe
  dir dist\UCom.exe
)
