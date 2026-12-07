@echo off
REM ChargeSentry - build all QNX binaries from a Windows Command Prompt.
REM
REM   1. Run qnxsdp-env.bat from your SDP 8.0 install folder IN THIS SAME WINDOW
REM      e.g.  C:\Users\<you>\qnx800\qnxsdp-env.bat
REM   2. cd to the ChargeSentry folder
REM   3. build_qnx.bat x86_64      (VirtualBox target)
REM      build_qnx.bat aarch64le   (Raspberry Pi 4B)
REM
REM Output goes to out\<arch>\ . Copy that folder to the target.

setlocal
set ARCH=%1
if "%ARCH%"=="" set ARCH=x86_64
if /I "%ARCH%"=="x86_64"    set VARIANT=gcc_ntox86_64
if /I "%ARCH%"=="aarch64le" set VARIANT=gcc_ntoaarch64le
if "%VARIANT%"=="" (
  echo Unknown arch "%ARCH%". Use x86_64 or aarch64le.
  exit /b 2
)

where q++ >nul 2>nul
if errorlevel 1 (
  echo q++ not found. Run qnxsdp-env.bat in this same Command Prompt first.
  exit /b 1
)

set OUT=out\%ARCH%
if not exist %OUT% mkdir %OUT%

REM No -static: QNX SDP 8.0 known issue 2937343.
REM -D_QNX_SOURCE: strict -std=c++17 sets __STRICT_ANSI__, which makes the QNX
REM headers hide POSIX/QNX APIs (clock_gettime, sigaction, nanosleep, ...).
set FLAGS=-V%VARIANT% -std=c++17 -D_QNX_SOURCE -O2 -Wall -Iinclude -Ifirmware\uno_watchdog
set COMMON=src\common\bay_logic.cpp src\common\ipc.cpp src\common\serial_link.cpp src\common\event_log.cpp
set LIBS=-lsocket -lm

call :build cs_isolator   "src\isolator\main.cpp %COMMON%"   || exit /b 1
call :build cs_bay1_net   "src\bay1_net\main.cpp %COMMON%"   || exit /b 1
call :build cs_bay2_sim   "src\bay2_sim\main.cpp %COMMON%"   || exit /b 1
call :build cs_ctl        "src\ctl\main.cpp %COMMON%"        || exit /b 1
call :build cs_supervisor "src\supervisor\main.cpp %COMMON%" || exit /b 1
call :build cs_uno_sim    "src\uno_sim\main.cpp %COMMON%"    || exit /b 1
call :build cs_fake_esp32 "src\tools\fake_esp32.cpp"         || exit /b 1
call :build cs_cpuload    "src\tools\cpuload.cpp"            || exit /b 1
call :build cs_report     "src\tools\report.cpp"             || exit /b 1
call :build chargesentry  "starter\chargesentry_starter.cpp" || exit /b 1
copy /Y scripts\*.sh %OUT%\ >nul
echo.
echo Built into %OUT%. Copy the folder to the target, then on QNX: chmod +x cs_* chargesentry *.sh
exit /b 0

:build
echo q++ %FLAGS% %~2 -o %OUT%\%1
q++ %FLAGS% %~2 -o %OUT%\%1 %LIBS%
if errorlevel 1 (
  echo *** build of %1 failed. Record the exact command and the FIRST error message.
  exit /b 1
)
exit /b 0
