@echo off
rem Same as build.ps1, for cmd or a double click. Arguments are passed on.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0build.ps1" %*
exit /b %ERRORLEVEL%
