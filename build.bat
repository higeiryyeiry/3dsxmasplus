@echo off
cd /d "%~dp0"
set BASH=C:\devkitPro\msys2\usr\bin\bash.exe
if not exist "%BASH%" (echo devkitPro not found at C:\devkitPro - edit BASH in build.bat & pause & exit /b 1)
set MSYSTEM=MSYS
set CHERE_INVOKING=1
"%BASH%" -lc "pacman -S --needed --noconfirm 3ds-dev 3ds-curl 3ds-mbedtls 3ds-zlib 3ds-jansson 3ds-pkg-config make gcc diffutils unzip && set -o pipefail && ./build.sh 2>&1 | tee log.txt"
if errorlevel 1 (echo BUILD FAILED) else (echo BUILD OK - christmasplus.cia is ready)
pause
