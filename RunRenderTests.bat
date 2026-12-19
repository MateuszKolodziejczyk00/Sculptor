@echo off
rem Runs render tests. Arguments are forwarded to RenderTests.py (e.g. "run --mode fast", "run --tag Perf", "run --tag Lights Fog", "run --tag MinValidation", "accept --failed", "report").
rem --tag takes all words up to the next option as separate tags and runs tests that have any of them.
rem Without arguments runs tests tagged Validation in robust mode.

if "%~1"=="" (
	python "%~dp0Source\Tools\RenderTests\Scripts\RenderTests.py" run
) else (
	python "%~dp0Source\Tools\RenderTests\Scripts\RenderTests.py" %*
)

exit /b %ERRORLEVEL%
