@echo off
REM Quick launcher for mfd_eval
REM Usage:
REM   run              - visual eval menu
REM   run --compare    - compare all solver variants
REM   run --replay     - replay grid viewer
REM   run --headless   - headless eval gates

set EXE=build\release\Release\mfd_eval.exe
if not exist %EXE% (
    echo Building Release...
    cmake --build build/release --config Release --target mfd_eval
)
%EXE% %*
